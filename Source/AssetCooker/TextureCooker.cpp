#include "TextureCooker.hpp"
#include "Importers.hpp"

#include <FileIO.hpp>
#include <FastIO.hpp>
#include <Log.hpp>

#ifndef NOMINMAX
	#define NOMINMAX
#endif
#include <DirectXTex.h>

#if defined(_WIN32)
	#include <objbase.h>
#endif

#include <algorithm>
#include <cctype>
#include <charconv>
#include <string>

namespace Rhapsody::AssetCooker
{
	using namespace Assets;
	using namespace DirectX;

	namespace
	{
		using Log::Category;

		void ensure_com_initialized() noexcept
		{
#if defined(_WIN32)
			thread_local const bool initialized{ [] {
				(void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
				return true;
			}() };
			(void)initialized;
#endif
		}

		[[nodiscard]] std::string lower(std::string text)
		{
			std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return text;
		}

		[[nodiscard]] Result<ScratchImage> decode_image(std::span<const std::byte> bytes, std::string_view extension, TextureUsage usage, std::string_view name)
		{
			const bool srgb{ usage == TextureUsage::ColorSRGB };

			ScratchImage image{};
			HRESULT      result{ E_FAIL };

			const auto starts_with{ [&](std::string_view magic) {
				return bytes.size() >= magic.size() && std::equal(magic.begin(), magic.end(), reinterpret_cast<const char*>(bytes.data()));
			} };

			if (starts_with("DDS "))
			{
				result = LoadFromDDSMemory(bytes.data(), bytes.size(), DDS_FLAGS_NONE, nullptr, image);
			}
			else if (starts_with("#?RADIANCE") || starts_with("#?RGBE") || extension == ".hdr")
			{
				result = LoadFromHDRMemory(bytes.data(), bytes.size(), nullptr, image);
			}
			else if (extension == ".tga")
			{
				result = LoadFromTGAMemory(bytes.data(), bytes.size(), srgb ? TGA_FLAGS_DEFAULT_SRGB : TGA_FLAGS_IGNORE_SRGB, nullptr, image);
			}
			else
			{
#if defined(_WIN32)
				result = LoadFromWICMemory(bytes.data(), bytes.size(), srgb ? WIC_FLAGS_DEFAULT_SRGB : WIC_FLAGS_IGNORE_SRGB, nullptr, image);
#endif
			}

			if (FAILED(result))
			{
				return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "cannot decode image '{}' (HRESULT 0x{:08X})", name, static_cast<u32>(result));
			}

			return image;
		}

		[[nodiscard]] Status check(HRESULT result, std::string_view what, std::string_view name)
		{
			if (FAILED(result))
			{
				return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "{} failed for '{}' (HRESULT 0x{:08X})", what, name, static_cast<u32>(result));
			}
			return success();
		}

		[[nodiscard]] DXGI_FORMAT target_format(TextureUsage usage) noexcept
		{
			switch (usage)
			{
				case TextureUsage::ColorSRGB:    return DXGI_FORMAT_BC7_UNORM_SRGB;
				case TextureUsage::ColorLinear:  return DXGI_FORMAT_BC7_UNORM;
				case TextureUsage::Packed:       return DXGI_FORMAT_BC7_UNORM;
				case TextureUsage::Normal:       return DXGI_FORMAT_BC5_UNORM;
				case TextureUsage::Mask:         return DXGI_FORMAT_BC4_UNORM;
				case TextureUsage::HDR:          return DXGI_FORMAT_BC6H_UF16;
				case TextureUsage::Uncompressed: return DXGI_FORMAT_R8G8B8A8_UNORM;
			}
			return DXGI_FORMAT_BC7_UNORM;
		}

		[[nodiscard]] DXGI_FORMAT working_format(TextureUsage usage) noexcept
		{
			switch (usage)
			{
				case TextureUsage::HDR:       return DXGI_FORMAT_R32G32B32A32_FLOAT;
				case TextureUsage::ColorSRGB: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
				default:                      return DXGI_FORMAT_R8G8B8A8_UNORM;
			}
		}

		struct SourceBytes
		{
			FastIO::FileData                   file{};
			std::vector<std::byte>             embedded{};
			std::string                        extension{};
			std::vector<std::filesystem::path> dependencies{};

			[[nodiscard]] std::span<const std::byte> bytes() const noexcept
			{
				return embedded.empty() ? file.bytes() : std::span<const std::byte>{ embedded };
			}
		};

		[[nodiscard]] Result<SourceBytes> load_source(const TextureRequest& request, const std::filesystem::path& asset_root)
		{
			const std::string path{ normalize_asset_path(request.path).string() };

			// "<container>#<index>": an image embedded in a glTF / FBX file.
			if (const usize hash{ path.find('#') }; hash != std::string::npos)
			{
				const std::filesystem::path container{ asset_root / std::filesystem::path{ std::u8string{ path.begin(), path.begin() + static_cast<isize>(hash) } } };
				const std::string_view      index_text{ std::string_view{ path }.substr(hash + 1) };

				u32 index{};
				if (std::from_chars(index_text.data(), index_text.data() + index_text.size(), index).ec != std::errc{})
				{
					return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "bad embedded image reference '{}'", path);
				}

				const std::string extension{ lower(container.extension().string()) };
				auto embedded{ extension == ".gltf" || extension == ".glb" ? load_gltf_image(container, index) : load_ufbx_texture(container, index) };
				if (!embedded)
				{
					return std::unexpected(std::move(embedded).error());
				}

				return SourceBytes{ .embedded = std::move(embedded->bytes), .extension = lower(embedded->extension_hint), .dependencies = std::move(embedded->dependencies) };
			}

			const std::filesystem::path file{ asset_root / std::filesystem::path{ std::u8string{ path.begin(), path.end() } } };
			auto data{ FastIO::read(file) };
			if (!data)
			{
				return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "cannot read texture '{}': {:s}", file.string(), data.error());
			}

			return SourceBytes{ .file = std::move(*data), .extension = lower(file.extension().string()), .dependencies = { file } };
		}
	}

	Result<CookResult> cook_texture(const TextureRequest& request, const std::filesystem::path& asset_root, const TextureCookSettings& settings)
	{
		ensure_com_initialized();
		const std::string& name{ request.path };

		RH_TRY_QUIET(SourceBytes source, load_source(request, asset_root));
		RH_TRY_QUIET(ScratchImage image, decode_image(source.bytes(), source.extension, request.usage, name));

		if (IsCompressed(image.GetMetadata().format))
		{
			ScratchImage decompressed{};
			RH_CHECK_QUIET(check(Decompress(image.GetImages(), image.GetImageCount(), image.GetMetadata(), DXGI_FORMAT_UNKNOWN, decompressed), "Decompress", name));
			image = std::move(decompressed);
		}

		const DXGI_FORMAT working{ working_format(request.usage) };
		if (image.GetMetadata().format != working)
		{
			ScratchImage converted{};
			RH_CHECK_QUIET(check(Convert(image.GetImages(), image.GetImageCount(), image.GetMetadata(), working, TEX_FILTER_DEFAULT, TEX_THRESHOLD_DEFAULT, converted), "Convert", name));
			image = std::move(converted);
		}

		const DXGI_FORMAT target{ target_format(request.usage) };
		const bool        block_compressed{ IsCompressed(target) };

		{
			const TexMetadata& meta{ image.GetMetadata() };
			const usize        width{ block_compressed ? (meta.width + 3) / 4 * 4 : meta.width };
			const usize        height{ block_compressed && meta.height > 1 ? (meta.height + 3) / 4 * 4 : meta.height };

			if (width != meta.width || height != meta.height)
			{
				RH_LOG_DEBUG(Category::Assets, "'{}': resizing {}x{} -> {}x{} for block compression", name, meta.width, meta.height, width, height);

				ScratchImage resized{};
				RH_CHECK_QUIET(check(Resize(image.GetImages(), image.GetImageCount(), meta, width, height, TEX_FILTER_CUBIC | TEX_FILTER_FORCE_NON_WIC, resized), "Resize", name));
				image = std::move(resized);
			}
		}

		if (request.generate_mips && image.GetMetadata().mipLevels == 1 && (image.GetMetadata().width > 1 || image.GetMetadata().height > 1))
		{
			ScratchImage mips{};
			RH_CHECK_QUIET(check(GenerateMipMaps(image.GetImages(), image.GetImageCount(), image.GetMetadata(), TEX_FILTER_BOX | TEX_FILTER_FORCE_NON_WIC, 0, mips), "GenerateMipMaps", name));
			image = std::move(mips);
		}

		if (request.usage == TextureUsage::Normal)
		{
			ScratchImage renormalized{};
			RH_CHECK_QUIET(check(TransformImage(
				image.GetImages(), image.GetImageCount(), image.GetMetadata(),
				[](XMVECTOR* out, const XMVECTOR* in, usize width, usize) {
					for (usize x{}; x < width; ++x)
					{
						const XMVECTOR n{ XMVectorMultiplyAdd(in[x], g_XMTwo, g_XMNegativeOne) };
						const XMVECTOR unit{ XMVector3Normalize(XMVectorSetZ(n, std::max(XMVectorGetZ(n), 0.0f))) };
						out[x] = XMVectorSetW(XMVectorMultiplyAdd(unit, g_XMOneHalf, g_XMOneHalf), 1.0f);
					}
				},
				renormalized), "TransformImage (renormalise)", name));
			image = std::move(renormalized);
		}

		if (block_compressed)
		{
			TEX_COMPRESS_FLAGS flags{ TEX_COMPRESS_PARALLEL };
			if (!settings.high_quality)
			{
				flags |= TEX_COMPRESS_BC7_QUICK;
			}

			ScratchImage compressed{};
			RH_CHECK_QUIET(check(Compress(image.GetImages(), image.GetImageCount(), image.GetMetadata(), target, flags, TEX_THRESHOLD_DEFAULT, compressed), "Compress", name));
			image = std::move(compressed);
		}
		else if (image.GetMetadata().format != target)
		{
			ScratchImage converted{};
			RH_CHECK_QUIET(check(Convert(image.GetImages(), image.GetImageCount(), image.GetMetadata(), target, TEX_FILTER_DEFAULT, TEX_THRESHOLD_DEFAULT, converted), "Convert", name));
			image = std::move(converted);
		}

		const TexMetadata& meta{ image.GetMetadata() };

		TextureHeader header{
			.dxgi_format = static_cast<u32>(meta.format),
			.width = static_cast<u32>(meta.width),
			.height = static_cast<u32>(meta.height),
			.depth = static_cast<u32>(meta.depth),
			.mip_count = static_cast<u16>(meta.mipLevels),
			.array_size = static_cast<u16>(meta.arraySize),
			.dimension = meta.dimension == TEX_DIMENSION_TEXTURE3D ? TextureDimension::Texture3D
				: meta.dimension == TEX_DIMENSION_TEXTURE1D ? TextureDimension::Texture1D : TextureDimension::Texture2D,
			.flags = (meta.IsCubemap() ? TextureFlags::Cubemap : TextureFlags::None) | (IsSRGB(meta.format) ? TextureFlags::SRGB : TextureFlags::None),
		};

		std::vector<TextureSubresource> subresources{};
		std::vector<std::byte>                 data{};

		for (usize layer{}; layer < meta.arraySize; ++layer)
		{
			for (usize mip{}; mip < meta.mipLevels; ++mip)
			{
				const usize  depth{ std::max<usize>(meta.depth >> mip, 1) };
				const Image* slice{ image.GetImage(mip, layer, 0) };

				if (!slice)
				{
					return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "'{}': missing subresource layer {} mip {}", name, layer, mip);
				}

				const usize size{ slice->slicePitch * depth };
				const usize offset{ (data.size() + 15) / 16 * 16 };
				data.resize(offset + size);
				std::memcpy(data.data() + offset, slice->pixels, size);

				subresources.push_back({
					.offset = offset,
					.size = size,
					.row_pitch = static_cast<u32>(slice->rowPitch),
					.slice_pitch = static_cast<u32>(slice->slicePitch),
					.width = static_cast<u32>(slice->width),
					.height = static_cast<u32>(slice->height),
					.depth = static_cast<u32>(depth),
				});
			}
		}

		return CookResult{
			.payload = write_texture_payload(header, subresources, data),
			.dependencies = std::move(source.dependencies),
		};
	}
}
