#include "Importers.hpp"

#include <FastIO.hpp>
#include <FileIO.hpp>
#include <Log.hpp>

#include <fastgltf/core.hpp>
#include <fastgltf/dxmath_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

#include <meshoptimizer.h>

#include <DirectXMath.h>

#include <unordered_map>

namespace Rhapsody::AssetCooker
{
	using namespace Assets;
	using namespace DirectX;

	namespace
	{
		using Log::Category;

		constexpr auto GLTF_EXTENSIONS{
			fastgltf::Extensions::KHR_mesh_quantization |
			fastgltf::Extensions::KHR_texture_transform |
			fastgltf::Extensions::KHR_materials_emissive_strength |
			fastgltf::Extensions::MSFT_texture_dds |
			fastgltf::Extensions::EXT_texture_webp |
			fastgltf::Extensions::EXT_meshopt_compression
		};

		[[nodiscard]] std::string_view gltf_error(fastgltf::Error error) noexcept
		{
			return fastgltf::getErrorMessage(error);
		}

		[[nodiscard]] Result<fastgltf::Asset> parse_gltf(const std::filesystem::path& path)
		{
			auto data{ fastgltf::GltfDataBuffer::FromPath(path) };
			if (data.error() != fastgltf::Error::None)
			{
				return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "cannot read glTF '{}': {}", path.string(), gltf_error(data.error()));
			}

			fastgltf::Parser parser{ GLTF_EXTENSIONS };
			auto             asset{ parser.loadGltf(data.get(), path.parent_path(), fastgltf::Options::None) };

			if (asset.error() != fastgltf::Error::None)
			{
				return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "cannot parse glTF '{}': {}", path.string(), gltf_error(asset.error()));
			}

			return std::move(asset.get());
		}

		struct GltfBuffers
		{
			std::vector<FastIO::FileData>                       owned{};
			std::vector<std::span<const std::byte>>             buffers{};
			std::unordered_map<usize, std::vector<std::byte>>   decoded_views{};
		};

		[[nodiscard]] Result<GltfBuffers> load_buffers(const fastgltf::Asset& asset, const std::filesystem::path& directory, std::vector<std::filesystem::path>& dependencies)
		{
			GltfBuffers result{};
			result.owned.reserve(asset.buffers.size());

			for (const fastgltf::Buffer& buffer : asset.buffers)
			{
				std::span<const std::byte> bytes{};

				if (const auto* array{ std::get_if<fastgltf::sources::Array>(&buffer.data) })
				{
					bytes = { array->bytes.data(), array->bytes.size_bytes() };
				}
				else if (const auto* view{ std::get_if<fastgltf::sources::ByteView>(&buffer.data) })
				{
					bytes = view->bytes;
				}
				else if (const auto* vector{ std::get_if<fastgltf::sources::Vector>(&buffer.data) })
				{
					bytes = { vector->bytes.data(), vector->bytes.size() };
				}
				else if (const auto* uri{ std::get_if<fastgltf::sources::URI>(&buffer.data) })
				{
					const std::filesystem::path file{ directory / uri->uri->fspath() };
					auto contents{ FastIO::read(file) };
					if (!contents)
					{
						return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "glTF buffer '{}': {:s}", file.string(), contents.error());
					}

					dependencies.push_back(file);

					const FastIO::FileData& owned{ result.owned.emplace_back(std::move(*contents)) };

					if (uri->fileByteOffset > owned.size() || owned.size() - uri->fileByteOffset < buffer.byteLength)
					{
						return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "glTF buffer '{}' is shorter than declared", file.string());
					}

					bytes = owned.bytes().subspan(uri->fileByteOffset, buffer.byteLength);
				}

				result.buffers.push_back(bytes);
			}

			for (usize index{}; index < asset.bufferViews.size(); ++index)
			{
				const fastgltf::BufferView& view{ asset.bufferViews[index] };
				if (!view.meshoptCompression)
				{
					continue;
				}

				const fastgltf::CompressedBufferView& compressed{ *view.meshoptCompression };
				const auto source{ result.buffers[compressed.bufferIndex].subspan(compressed.byteOffset, compressed.byteLength) };
				const auto* input{ reinterpret_cast<const unsigned char*>(source.data()) };

				std::vector<std::byte> decoded(compressed.count * compressed.byteStride);
				int status{ -1 };

				switch (compressed.mode)
				{
					case fastgltf::MeshoptCompressionMode::Attributes:
						status = meshopt_decodeVertexBuffer(decoded.data(), compressed.count, compressed.byteStride, input, source.size());
						break;
					case fastgltf::MeshoptCompressionMode::Triangles:
						status = meshopt_decodeIndexBuffer(decoded.data(), compressed.count, compressed.byteStride, input, source.size());
						break;
					case fastgltf::MeshoptCompressionMode::Indices:
						status = meshopt_decodeIndexSequence(decoded.data(), compressed.count, compressed.byteStride, input, source.size());
						break;
				}

				if (status != 0)
				{
					return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "EXT_meshopt_compression: cannot decode buffer view {}", index);
				}

				switch (compressed.filter)
				{
					case fastgltf::MeshoptCompressionFilter::None:        break;
					case fastgltf::MeshoptCompressionFilter::Octahedral:  meshopt_decodeFilterOct(decoded.data(), compressed.count, compressed.byteStride); break;
					case fastgltf::MeshoptCompressionFilter::Quaternion:  meshopt_decodeFilterQuat(decoded.data(), compressed.count, compressed.byteStride); break;
					case fastgltf::MeshoptCompressionFilter::Exponential: meshopt_decodeFilterExp(decoded.data(), compressed.count, compressed.byteStride); break;
					default:
						return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "EXT_meshopt_compression: unsupported filter on buffer view {}", index);
				}

				result.decoded_views.emplace(index, std::move(decoded));
			}

			return result;
		}

		struct BufferAdapter
		{
			const GltfBuffers* buffers{};

			[[nodiscard]] std::span<const std::byte> operator()(const fastgltf::Asset& asset, usize view_index) const
			{
				if (const auto it{ buffers->decoded_views.find(view_index) }; it != buffers->decoded_views.end())
				{
					return it->second;
				}

				const fastgltf::BufferView& view{ asset.bufferViews[view_index] };
				return buffers->buffers[view.bufferIndex].subspan(view.byteOffset, view.byteLength);
			}
		};

		template <typename T>
		[[nodiscard]] std::vector<T> read_accessor(const fastgltf::Asset& asset, usize accessor_index, const BufferAdapter& adapter)
		{
			const fastgltf::Accessor& accessor{ asset.accessors[accessor_index] };
			std::vector<T>            values(accessor.count);
			fastgltf::copyFromAccessor<T>(asset, accessor, values.data(), adapter);
			return values;
		}

		[[nodiscard]] std::optional<usize> find_attribute(const fastgltf::Primitive& primitive, std::string_view name)
		{
			const auto it{ primitive.findAttribute(name) };
			return it != primitive.attributes.end() ? std::optional<usize>{ it->accessorIndex } : std::nullopt;
		}

		[[nodiscard]] std::optional<usize> texture_image(const fastgltf::Asset& asset, usize texture_index)
		{
			if (texture_index >= asset.textures.size())
			{
				return std::nullopt;
			}

			const fastgltf::Texture& texture{ asset.textures[texture_index] };
			if (texture.imageIndex) return texture.imageIndex;
			if (texture.ddsImageIndex) return texture.ddsImageIndex;
			if (texture.webpImageIndex) return texture.webpImageIndex;
			return std::nullopt;
		}

		[[nodiscard]] std::string image_asset_path(
			const fastgltf::Asset&       asset,
			usize                  image_index,
			const std::filesystem::path& gltf_path,
			const ImportContext&         context)
		{
			const fastgltf::Image& image{ asset.images[image_index] };

			if (const auto* uri{ std::get_if<fastgltf::sources::URI>(&image.data) })
			{
				return to_asset_path(gltf_path.parent_path() / uri->uri->fspath(), context.asset_root);
			}

			return fmt::format("{}#{}", to_asset_path(gltf_path, context.asset_root), image_index);
		}

		[[nodiscard]] AlphaMode convert(fastgltf::AlphaMode mode) noexcept
		{
			switch (mode)
			{
				case fastgltf::AlphaMode::Mask:  return AlphaMode::Mask;
				case fastgltf::AlphaMode::Blend: return AlphaMode::Blend;
				default:                         return AlphaMode::Opaque;
			}
		}

		[[nodiscard]] ImportedMaterial convert_material(
			const fastgltf::Asset&       asset,
			const fastgltf::Material&    material,
			const std::filesystem::path& gltf_path,
			const ImportContext&         context)
		{
			ImportedMaterial result{ .name = std::string{ material.name } };
			MeshMaterial&    factors{ result.factors };

			const auto& base{ material.pbrData.baseColorFactor };
			factors.base_color_factor = { base[0], base[1], base[2], base[3] };

			const XMVECTOR emissive{ XMVectorSet(material.emissiveFactor[0], material.emissiveFactor[1], material.emissiveFactor[2], 0.0f) };
			XMStoreFloat3(&factors.emissive_factor, XMVectorScale(emissive, material.emissiveStrength));

			factors.metallic_factor = material.pbrData.metallicFactor;
			factors.roughness_factor = material.pbrData.roughnessFactor;
			factors.alpha_mode = convert(material.alphaMode);
			factors.alpha_cutoff = material.alphaCutoff;
			factors.double_sided = material.doubleSided ? 1u : 0u;

			const auto assign{ [&](TextureSlot slot, usize texture_index) {
				if (const auto image{ texture_image(asset, texture_index) })
				{
					result.textures[static_cast<u32>(slot)] = image_asset_path(asset, *image, gltf_path, context);
				}
			} };

			if (material.pbrData.baseColorTexture)         assign(TextureSlot::BaseColor, material.pbrData.baseColorTexture->textureIndex);
			if (material.pbrData.metallicRoughnessTexture) assign(TextureSlot::MetallicRoughness, material.pbrData.metallicRoughnessTexture->textureIndex);
			if (material.emissiveTexture)                  assign(TextureSlot::Emissive, material.emissiveTexture->textureIndex);

			if (material.normalTexture)
			{
				assign(TextureSlot::Normal, material.normalTexture->textureIndex);
				factors.normal_scale = material.normalTexture->scale;
			}

			if (material.occlusionTexture)
			{
				assign(TextureSlot::Occlusion, material.occlusionTexture->textureIndex);
				factors.occlusion_strength = material.occlusionTexture->strength;
			}

			return result;
		}
	}

	Result<ImportedScene> import_gltf(const std::filesystem::path& path, const ImportContext& context)
	{
		RH_TRY_QUIET(fastgltf::Asset asset, parse_gltf(path));

		ImportedScene scene{};
		scene.dependencies.push_back(path);

		RH_TRY_QUIET(const GltfBuffers buffers, load_buffers(asset, path.parent_path(), scene.dependencies));
		const BufferAdapter adapter{ &buffers };

		for (const fastgltf::Material& material : asset.materials)
		{
			scene.materials.push_back(convert_material(asset, material, path, context));
		}

		const u32 default_material{ static_cast<u32>(scene.materials.size()) };
		bool      default_material_used{};

		u32 skipped{};

		const auto add_mesh{ [&](usize mesh_index, const XMMATRIX& world) {
			const XMMATRIX normal_matrix{ XMMatrixTranspose(XMMatrixInverse(nullptr, world)) };
			const bool     mirrored{ XMVectorGetX(XMMatrixDeterminant(world)) < 0.0f };

			for (const fastgltf::Primitive& primitive : asset.meshes[mesh_index].primitives)
			{
				const auto position_accessor{ find_attribute(primitive, "POSITION") };
				if (primitive.type != fastgltf::PrimitiveType::Triangles || !position_accessor)
				{
					++skipped;
					continue;
				}

				ImportedPrimitive out{};
				out.positions = read_accessor<XMFLOAT3>(asset, *position_accessor, adapter);

				if (const auto accessor{ find_attribute(primitive, "NORMAL") })     out.normals = read_accessor<XMFLOAT3>(asset, *accessor, adapter);
				if (const auto accessor{ find_attribute(primitive, "TANGENT") })    out.tangents = read_accessor<XMFLOAT4>(asset, *accessor, adapter);
				if (const auto accessor{ find_attribute(primitive, "TEXCOORD_0") }) out.uvs = read_accessor<XMFLOAT2>(asset, *accessor, adapter);

				if (const auto accessor{ find_attribute(primitive, "COLOR_0") })
				{
					if (asset.accessors[*accessor].type == fastgltf::AccessorType::Vec3)
					{
						for (const XMFLOAT3& rgb : read_accessor<XMFLOAT3>(asset, *accessor, adapter))
						{
							out.colors.push_back({ rgb.x, rgb.y, rgb.z, 1.0f });
						}
					}
					else
					{
						out.colors = read_accessor<XMFLOAT4>(asset, *accessor, adapter);
					}
				}

				if (primitive.indicesAccessor)
				{
					out.indices = read_accessor<u32>(asset, *primitive.indicesAccessor, adapter);
				}
				else
				{
					out.indices.resize(out.positions.size());
					for (u32 i{}; i < out.indices.size(); ++i)
					{
						out.indices[i] = i;
					}
				}

				out.indices.resize(out.indices.size() / 3 * 3);

				XMVector3TransformCoordStream(out.positions.data(), sizeof(XMFLOAT3), out.positions.data(), sizeof(XMFLOAT3), out.positions.size(), world);

				for (XMFLOAT3& normal : out.normals)
				{
					XMStoreFloat3(&normal, XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&normal), normal_matrix)));
				}

				for (XMFLOAT4& tangent : out.tangents)
				{
					const XMVECTOR direction{ XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat4(&tangent), world)) };
					XMStoreFloat4(&tangent, XMVectorSetW(direction, tangent.w));
				}

				if (mirrored)
				{
					for (usize i{}; i < out.indices.size(); i += 3)
					{
						std::swap(out.indices[i + 1], out.indices[i + 2]);
					}
				}

				if (primitive.materialIndex && *primitive.materialIndex < scene.materials.size())
				{
					out.material = static_cast<u32>(*primitive.materialIndex);
				}
				else
				{
					out.material = default_material;
					default_material_used = true;
				}

				scene.primitives.push_back(std::move(out));
			}
		} };

		if (!asset.scenes.empty())
		{
			const usize scene_index{ asset.defaultScene.value_or(0) };

			fastgltf::iterateSceneNodes(asset, scene_index, fastgltf::math::fmat4x4{}, [&](fastgltf::Node& node, const fastgltf::math::fmat4x4& matrix) {
				if (node.meshIndex)
				{
					const XMMATRIX world{ XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(&matrix[0][0])) };
					add_mesh(*node.meshIndex, world);
				}
			});
		}
		else
		{
			for (usize mesh{}; mesh < asset.meshes.size(); ++mesh)
			{
				add_mesh(mesh, XMMatrixIdentity());
			}
		}

		if (default_material_used)
		{
			scene.materials.push_back({ .name = "default" });
		}

		if (skipped != 0)
		{
			RH_LOG_WARN(Category::Assets, "'{}': skipped {} non-triangle primitive(s)", path.string(), skipped);
		}

		if (scene.primitives.empty())
		{
			return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "'{}' contains no triangle geometry", path.string());
		}

		return scene;
	}

	Result<EmbeddedImage> load_gltf_image(const std::filesystem::path& container, u32 image_index)
	{
		RH_TRY_QUIET(const fastgltf::Asset asset, parse_gltf(container));

		if (image_index >= asset.images.size())
		{
			return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "'{}' has no image {}", container.string(), image_index);
		}

		EmbeddedImage result{};
		result.dependencies.push_back(container);

		const auto extension_for{ [](fastgltf::MimeType mime) -> std::string {
			switch (mime)
			{
				case fastgltf::MimeType::PNG:  return ".png";
				case fastgltf::MimeType::JPEG: return ".jpg";
				case fastgltf::MimeType::DDS:  return ".dds";
				case fastgltf::MimeType::WEBP: return ".webp";
				default:                       return {};
			}
		} };

		const auto copy_bytes{ [&](std::span<const std::byte> bytes) {
			result.bytes.resize(bytes.size());
			std::memcpy(result.bytes.data(), bytes.data(), bytes.size());
		} };

		const fastgltf::Image& image{ asset.images[image_index] };

		if (const auto* view{ std::get_if<fastgltf::sources::BufferView>(&image.data) })
		{
			RH_TRY_QUIET(const GltfBuffers buffers, load_buffers(asset, container.parent_path(), result.dependencies));
			copy_bytes(BufferAdapter{ &buffers }(asset, view->bufferViewIndex));
			result.extension_hint = extension_for(view->mimeType);
		}
		else if (const auto* array{ std::get_if<fastgltf::sources::Array>(&image.data) })
		{
			copy_bytes({ array->bytes.data(), array->bytes.size_bytes() });
			result.extension_hint = extension_for(array->mimeType);
		}
		else if (const auto* uri{ std::get_if<fastgltf::sources::URI>(&image.data) })
		{
			const std::filesystem::path file{ container.parent_path() / uri->uri->fspath() };
			RH_TRY_QUIET(const FastIO::FileData data, FastIO::read(file));
			copy_bytes(data.bytes());
			result.dependencies.push_back(file);
			result.extension_hint = file.extension().string();
		}
		else
		{
			return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "'{}': image {} has an unsupported data source", container.string(), image_index);
		}

		return result;
	}

	std::string to_asset_path(const std::filesystem::path& file, const std::filesystem::path& asset_root)
	{
		std::error_code error{};
		const auto relative{ std::filesystem::relative(file, asset_root, error) };
		return normalize_asset_path((error || relative.empty() ? std::filesystem::absolute(file, error) : relative).generic_string()).string();
	}
}
