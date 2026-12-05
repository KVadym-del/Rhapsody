#include "AssetTypes.hpp"
#include "FileIO.hpp"

#include <meshoptimizer.h>

#include <algorithm>

namespace Rhapsody::Assets
{
	namespace
	{
		constexpr u32 SHADER_REQUEST_VERSION{ 1 };
		constexpr u32 TEXTURE_REQUEST_VERSION{ 1 };
		constexpr u32 MESH_REQUEST_VERSION{ 1 };
		constexpr u32 LEVEL_REQUEST_VERSION{ 1 };

		Hasher& add_identity(Hasher& hasher, const Hash128& guid, std::string_view path)
		{
			if (!guid.is_zero())
			{
				return hasher.add(u8{ 1 }).add_hash(guid);
			}
			return hasher.add_string(normalize_asset_path(path).string());
		}

		[[nodiscard]] bool contains_token(std::string_view name, std::string_view token) noexcept
		{
			const std::string dotted{ std::string{ "." } + std::string{ token } };
			return name.find(dotted + ".") != std::string_view::npos || name.ends_with(dotted);
		}
	}

	// =========================================================================================
	// Shaders
	// =========================================================================================

	ShaderStage infer_shader_stage(std::string_view path) noexcept
	{
		const usize slash{ path.find_last_of("/\\") };
		const std::string_view name{ slash == std::string_view::npos ? path : path.substr(slash + 1) };

		struct Rule { std::string_view token; ShaderStage stage; };
		static constexpr Rule RULES[]{
			{ "vs", ShaderStage::Vertex }, { "vert", ShaderStage::Vertex },
			{ "fs", ShaderStage::Fragment }, { "ps", ShaderStage::Fragment }, { "frag", ShaderStage::Fragment },
			{ "cs", ShaderStage::Compute }, { "comp", ShaderStage::Compute },
			{ "gs", ShaderStage::Geometry }, { "geom", ShaderStage::Geometry },
			{ "hs", ShaderStage::TessControl }, { "tesc", ShaderStage::TessControl },
			{ "ds", ShaderStage::TessEvaluation }, { "tese", ShaderStage::TessEvaluation },
			{ "ms", ShaderStage::Mesh }, { "mesh", ShaderStage::Mesh },
			{ "as", ShaderStage::Task }, { "ts", ShaderStage::Task }, { "task", ShaderStage::Task },
		};

		for (const Rule& rule : RULES)
		{
			if (contains_token(name, rule.token))
			{
				return rule.stage;
			}
		}

		return ShaderStage::Unknown;
	}

	std::string_view to_string(ShaderStage stage) noexcept
	{
		switch (stage)
		{
			case ShaderStage::Vertex:         return "vertex";
			case ShaderStage::Fragment:       return "fragment";
			case ShaderStage::Compute:        return "compute";
			case ShaderStage::Geometry:       return "geometry";
			case ShaderStage::TessControl:    return "tess-control";
			case ShaderStage::TessEvaluation: return "tess-evaluation";
			case ShaderStage::Mesh:           return "mesh";
			case ShaderStage::Task:           return "task";
			case ShaderStage::Unknown:        break;
		}
		return "unknown";
	}

	std::string_view to_string(ShaderTarget target) noexcept
	{
		switch (target)
		{
			case ShaderTarget::DXBC:  return "DXBC";
			case ShaderTarget::DXIL:  return "DXIL";
			case ShaderTarget::SPIRV: return "SPIR-V";
		}
		return "unknown";
	}

	ShaderStage ShaderRequest::resolved_stage() const noexcept
	{
		return stage != ShaderStage::Unknown ? stage : infer_shader_stage(path);
	}

	Hash128 ShaderRequest::id() const
	{
		std::vector<ShaderDefine> sorted{ defines };
		std::ranges::sort(sorted, {}, &ShaderDefine::name);

		Hasher hasher{};
		hasher.add(AssetType::Shader).add(SHADER_REQUEST_VERSION)
			.add_string(normalize_asset_path(path).string())
			.add_string(entry_point)
			.add(resolved_stage())
			.add(target)
			.add(debug_info)
			.add(optimize);

		if (target != ShaderTarget::DXBC)
		{
			hasher.add(shader_model_major).add(shader_model_minor);
		}

		if (target == ShaderTarget::SPIRV)
		{
			hasher.add(vk_shifts);
		}

		hasher.add(static_cast<u64>(sorted.size()));
		for (const ShaderDefine& define : sorted)
		{
			hasher.add_string(define.name).add_string(define.value);
		}

		return hasher.finish();
	}

	// =========================================================================================
	// Request log
	// =========================================================================================

	namespace
	{
		[[nodiscard]] std::vector<std::string_view> split(std::string_view text, char separator)
		{
			std::vector<std::string_view> parts{};
			usize start{};
			for (;;)
			{
				const usize end{ text.find(separator, start) };
				parts.push_back(text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
				if (end == std::string_view::npos)
				{
					return parts;
				}
				start = end + 1;
			}
		}

		template <typename T>
		[[nodiscard]] bool parse_number(std::string_view text, T& out) noexcept
		{
			u64 value{};
			if (text.empty())
			{
				return false;
			}

			for (const char c : text)
			{
				if (c < '0' || c > '9')
				{
					return false;
				}
				value = value * 10 + static_cast<u64>(c - '0');
			}

			out = static_cast<T>(value);
			return true;
		}
	}

	Hash128 request_id(const AnyRequest& request)
	{
		return std::visit([](const auto& r) { return r.id(); }, request);
	}

	std::string to_record_line(const AnyRequest& request)
	{
		if (const auto* shader{ std::get_if<ShaderRequest>(&request) })
		{
			std::string defines{};
			for (const ShaderDefine& define : shader->defines)
			{
				defines += fmt::format("{}{}={}", defines.empty() ? "" : ";", define.name, define.value);
			}

			return fmt::format(
				"shader\t{}\t{}\t{}\t{}\t{}\t{}\t{},{},{},{}\t{}\t{}\t{}",
				normalize_asset_path(shader->path).string(), shader->entry_point,
				static_cast<u32>(shader->resolved_stage()), static_cast<u32>(shader->target),
				shader->shader_model_major, shader->shader_model_minor,
				shader->vk_shifts.sampler, shader->vk_shifts.texture, shader->vk_shifts.constant_buffer, shader->vk_shifts.storage,
				shader->debug_info ? 1 : 0, shader->optimize ? 1 : 0, defines
			);
		}

		const auto guid_field{ [](const Hash128& guid) { return guid.is_zero() ? std::string{ "-" } : guid.to_hex(); } };

		if (const auto* texture{ std::get_if<TextureRequest>(&request) })
		{
			return fmt::format("texture\t{}\t{}\t{}\t{}", normalize_asset_path(texture->path).string(), static_cast<u32>(texture->usage), texture->generate_mips ? 1 : 0, guid_field(texture->guid));
		}

		if (const auto* level{ std::get_if<LevelRequest>(&request) })
		{
			return fmt::format("level\t{}", normalize_asset_path(level->path).string());
		}

		const auto& mesh{ std::get<MeshRequest>(request) };
		return fmt::format("mesh\t{}\t{}\t{}", normalize_asset_path(mesh.path).string(), mesh.generate_lods ? 1 : 0, guid_field(mesh.guid));
	}

	std::optional<AnyRequest> parse_record_line(std::string_view line)
	{
		while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
		{
			line.remove_suffix(1);
		}

		const std::vector<std::string_view> f{ split(line, '\t') };
		if (f.empty())
		{
			return std::nullopt;
		}

		if (f[0] == "shader" && f.size() == 11)
		{
			ShaderRequest request{ .path = std::string{ f[1] }, .entry_point = std::string{ f[2] } };
			u32 stage{}, target{}, debug{}, optimize{};

			const std::vector<std::string_view> shifts{ split(f[7], ',') };
			const bool ok{
				parse_number(f[3], stage) && parse_number(f[4], target) &&
				parse_number(f[5], request.shader_model_major) && parse_number(f[6], request.shader_model_minor) &&
				shifts.size() == 4 &&
				parse_number(shifts[0], request.vk_shifts.sampler) && parse_number(shifts[1], request.vk_shifts.texture) &&
				parse_number(shifts[2], request.vk_shifts.constant_buffer) && parse_number(shifts[3], request.vk_shifts.storage) &&
				parse_number(f[8], debug) && parse_number(f[9], optimize) &&
				stage <= static_cast<u32>(ShaderStage::Task) && target <= static_cast<u32>(ShaderTarget::SPIRV)
			};

			if (!ok)
			{
				return std::nullopt;
			}

			request.stage = static_cast<ShaderStage>(stage);
			request.target = static_cast<ShaderTarget>(target);
			request.debug_info = debug != 0;
			request.optimize = optimize != 0;

			if (!f[10].empty())
			{
				for (const std::string_view define : split(f[10], ';'))
				{
					const usize eq{ define.find('=') };
					request.defines.push_back({ .name = std::string{ define.substr(0, eq) }, .value = eq == std::string_view::npos ? "1" : std::string{ define.substr(eq + 1) } });
				}
			}

			return request;
		}

		const auto parse_guid{ [&](usize index, Hash128& out) {
			return f.size() <= index || f[index] == "-" || Hash128::from_hex(f[index], out);
		} };

		if (f[0] == "level" && f.size() == 2)
		{
			return LevelRequest{ .path = std::string{ f[1] } };
		}

		if (f[0] == "texture" && (f.size() == 4 || f.size() == 5))
		{
			TextureRequest request{ .path = std::string{ f[1] } };
			u32 usage{}, mips{};
			if (!parse_number(f[2], usage) || !parse_number(f[3], mips) || usage > static_cast<u32>(TextureUsage::Uncompressed) || !parse_guid(4, request.guid))
			{
				return std::nullopt;
			}

			request.usage = static_cast<TextureUsage>(usage);
			request.generate_mips = mips != 0;
			return request;
		}

		if (f[0] == "mesh" && (f.size() == 3 || f.size() == 4))
		{
			MeshRequest request{ .path = std::string{ f[1] } };
			u32 lods{};
			if (!parse_number(f[2], lods) || !parse_guid(3, request.guid))
			{
				return std::nullopt;
			}

			request.generate_lods = lods != 0;
			return request;
		}

		return std::nullopt;
	}

	std::vector<std::byte> write_shader_payload(ShaderStage stage, ShaderTarget target, std::string_view entry_point, std::span<const std::byte> bytecode)
	{
		ByteWriter writer{};
		const usize header_offset{ writer.reserve(sizeof(ShaderHeader)) };

		ShaderHeader header{ .stage = stage, .target = target };

		header.entry_point_offset = static_cast<u32>(writer.write(entry_point.data(), entry_point.size()));
		header.entry_point_size = static_cast<u32>(entry_point.size());
		writer.write(u8{ 0 });

		header.bytecode_offset = static_cast<u32>(writer.align(16));
		header.bytecode_size = bytecode.size();
		writer.write_span(bytecode);

		writer.patch(header_offset, header);
		return std::move(writer.bytes());
	}

	Result<ShaderBinary> read_shader_payload(std::span<const std::byte> payload)
	{
		ShaderHeader header{};
		if (!read_at(payload, 0, header) ||
			!range_in_bounds(payload, header.entry_point_offset, header.entry_point_size) ||
			!range_in_bounds(payload, header.bytecode_offset, header.bytecode_size))
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "shader payload out of bounds");
		}

		ShaderBinary binary{ .stage = header.stage, .target = header.target };
		binary.entry_point.assign(reinterpret_cast<const char*>(payload.data() + header.entry_point_offset), header.entry_point_size);

		const auto bytecode{ payload.subspan(header.bytecode_offset, static_cast<usize>(header.bytecode_size)) };
		binary.bytecode.assign(bytecode.begin(), bytecode.end());
		return binary;
	}

	// =========================================================================================
	// Textures
	// =========================================================================================

	std::string_view to_string(TextureUsage usage) noexcept
	{
		switch (usage)
		{
			case TextureUsage::ColorSRGB:    return "color-srgb";
			case TextureUsage::ColorLinear:  return "color-linear";
			case TextureUsage::Normal:       return "normal";
			case TextureUsage::Mask:         return "mask";
			case TextureUsage::Packed:       return "packed";
			case TextureUsage::HDR:          return "hdr";
			case TextureUsage::Uncompressed: return "uncompressed";
		}
		return "unknown";
	}

	TextureUsage default_usage(TextureSlot slot) noexcept
	{
		switch (slot)
		{
			case TextureSlot::BaseColor:         return TextureUsage::ColorSRGB;
			case TextureSlot::Normal:            return TextureUsage::Normal;
			case TextureSlot::MetallicRoughness: return TextureUsage::Packed;
			case TextureSlot::Occlusion:         return TextureUsage::Mask;
			case TextureSlot::Emissive:          return TextureUsage::ColorSRGB;
			case TextureSlot::Count:             break;
		}
		return TextureUsage::ColorSRGB;
	}

	Hash128 TextureRequest::id() const
	{
		Hasher hasher{};
		hasher.add(AssetType::Texture).add(TEXTURE_REQUEST_VERSION);
		add_identity(hasher, guid, path);
		return hasher.add(usage).add(generate_mips).finish();
	}

	std::span<const std::byte> TextureData::subresource_bytes(u32 index) const noexcept
	{
		const TextureSubresource& sub{ subresources[index] };
		return std::span<const std::byte>{ payload }.subspan(header.data_offset + static_cast<usize>(sub.offset), static_cast<usize>(sub.size));
	}

	std::vector<std::byte> write_texture_payload(TextureHeader header, std::span<const TextureSubresource> subresources, std::span<const std::byte> data)
	{
		ByteWriter writer{};
		const usize header_offset{ writer.reserve(sizeof(TextureHeader)) };

		header.subresource_count = static_cast<u32>(subresources.size());
		header.subresources_offset = static_cast<u32>(writer.align(8));
		writer.write_span(subresources);

		header.data_offset = static_cast<u32>(writer.align(16));
		header.data_size = data.size();
		writer.write_span(data);

		writer.patch(header_offset, header);
		return std::move(writer.bytes());
	}

	Result<TextureData> read_texture_payload(std::vector<std::byte> payload)
	{
		TextureData texture{};
		if (!read_at(std::span<const std::byte>{ payload }, 0, texture.header))
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "texture payload smaller than its header");
		}

		const TextureHeader& header{ texture.header };

		if (header.subresource_count != u32{ header.mip_count } * header.array_size ||
			!read_array_at(std::span<const std::byte>{ payload }, header.subresources_offset, header.subresource_count, texture.subresources) ||
			!range_in_bounds(payload, header.data_offset, header.data_size))
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "texture payload out of bounds");
		}

		for (const TextureSubresource& sub : texture.subresources)
		{
			if (sub.offset > header.data_size || header.data_size - sub.offset < sub.size)
			{
				return make_error(ErrorCode::CORRUPTED_FILE, "texture subresource out of bounds");
			}
		}

		texture.payload = std::move(payload);
		return texture;
	}

	// =========================================================================================
	// Meshes
	// =========================================================================================

	Hash128 MeshRequest::id() const
	{
		Hasher hasher{};
		hasher.add(AssetType::Mesh).add(MESH_REQUEST_VERSION);
		add_identity(hasher, guid, path);
		return hasher.add(generate_lods).finish();
	}

	Hash128 LevelRequest::id() const
	{
		return Hasher{}
			.add(AssetType::Level).add(LEVEL_REQUEST_VERSION)
			.add_string(normalize_asset_path(path).string())
			.finish();
	}

	std::string_view MeshData::string(u32 offset) const noexcept
	{
		if (offset == INVALID_STRING || offset >= strings.size())
		{
			return {};
		}

		const char* begin{ strings.data() + offset };
		return { begin, std::char_traits<char>::length(begin) };
	}

	TextureRequest MeshData::texture_request(const MeshMaterial& material, TextureSlot slot) const
	{
		return { .path = std::string{ string(material.textures[static_cast<u32>(slot)]) }, .usage = default_usage(slot) };
	}

	std::vector<std::byte> write_mesh_payload(const MeshPayloadDesc& desc)
	{
		ByteWriter writer{};
		const usize header_offset{ writer.reserve(sizeof(MeshHeader)) };

		MeshHeader header{ desc.header };
		header.submesh_count = static_cast<u32>(desc.submeshes.size());
		header.material_count = static_cast<u32>(desc.materials.size());

		header.positions_offset = static_cast<u32>(writer.align(16));
		header.positions_size = static_cast<u32>(desc.positions.size());
		writer.write_span(desc.positions);

		header.attributes_offset = static_cast<u32>(writer.align(16));
		header.attributes_size = static_cast<u32>(desc.attributes.size());
		writer.write_span(desc.attributes);

		header.indices_offset = static_cast<u32>(writer.align(16));
		header.indices_size = static_cast<u32>(desc.indices.size());
		writer.write_span(desc.indices);

		header.submeshes_offset = static_cast<u32>(writer.align(8));
		writer.write_span(desc.submeshes);

		header.materials_offset = static_cast<u32>(writer.align(8));
		writer.write_span(desc.materials);

		header.strings_offset = static_cast<u32>(writer.size());
		header.strings_size = static_cast<u32>(desc.strings.size());
		writer.write(desc.strings.data(), desc.strings.size());

		writer.patch(header_offset, header);
		return std::move(writer.bytes());
	}

	Result<MeshData> read_mesh_payload(std::span<const std::byte> payload)
	{
		MeshData mesh{};
		if (!read_at(payload, 0, mesh.header))
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "mesh payload smaller than its header");
		}

		MeshHeader& header{ mesh.header };

		if (!range_in_bounds(payload, header.positions_offset, header.positions_size) ||
			!range_in_bounds(payload, header.attributes_offset, header.attributes_size) ||
			!range_in_bounds(payload, header.indices_offset, header.indices_size) ||
			!range_in_bounds(payload, header.strings_offset, header.strings_size) ||
			!read_array_at(payload, header.submeshes_offset, header.submesh_count, mesh.submeshes) ||
			!read_array_at(payload, header.materials_offset, header.material_count, mesh.materials))
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "mesh payload out of bounds");
		}

		if (header.position_stride != MESH_POSITION_STRIDE ||
			(header.attribute_stride != MESH_ATTRIBUTE_STRIDE && header.attribute_stride != MESH_ATTRIBUTE_STRIDE_WITH_COLOR))
		{
			return make_error_fmt(ErrorCode::CORRUPTED_FILE, "unsupported mesh strides {}/{}", header.position_stride, header.attribute_stride);
		}

		const usize vertex_count{ header.vertex_count };
		const usize index_count{ header.index_count };
		const usize index_size{ mesh.index32() ? 4u : 2u };

		const auto positions{ payload.subspan(header.positions_offset, header.positions_size) };
		const auto attributes{ payload.subspan(header.attributes_offset, header.attributes_size) };
		const auto indices{ payload.subspan(header.indices_offset, header.indices_size) };

		mesh.positions.resize(vertex_count * header.position_stride);
		mesh.attributes.resize(vertex_count * header.attribute_stride);
		mesh.indices.resize(index_count * index_size);

		switch (header.encoding)
		{
			case MeshEncoding::Raw:
			{
				if (positions.size() != mesh.positions.size() || attributes.size() != mesh.attributes.size() || indices.size() != mesh.indices.size())
				{
					return make_error(ErrorCode::CORRUPTED_FILE, "raw mesh stream size mismatch");
				}

				std::ranges::copy(positions, mesh.positions.begin());
				std::ranges::copy(attributes, mesh.attributes.begin());
				std::ranges::copy(indices, mesh.indices.begin());
				break;
			}
			case MeshEncoding::Meshopt:
			{
				if (meshopt_decodeVertexBuffer(mesh.positions.data(), vertex_count, header.position_stride, reinterpret_cast<const unsigned char*>(positions.data()), positions.size()) != 0 ||
					meshopt_decodeVertexBuffer(mesh.attributes.data(), vertex_count, header.attribute_stride, reinterpret_cast<const unsigned char*>(attributes.data()), attributes.size()) != 0)
				{
					return make_error(ErrorCode::ASSET_DECOMPRESSION_FAILED, "meshopt vertex decode failed");
				}

				if (meshopt_decodeIndexBuffer(mesh.indices.data(), index_count, index_size, reinterpret_cast<const unsigned char*>(indices.data()), indices.size()) != 0)
				{
					return make_error(ErrorCode::ASSET_DECOMPRESSION_FAILED, "meshopt index decode failed");
				}
				break;
			}
			default:
				return make_error_fmt(ErrorCode::CORRUPTED_FILE, "unknown mesh encoding {}", static_cast<u32>(header.encoding));
		}

		header.encoding = MeshEncoding::Raw;
		header.positions_size = static_cast<u32>(mesh.positions.size());
		header.attributes_size = static_cast<u32>(mesh.attributes.size());
		header.indices_size = static_cast<u32>(mesh.indices.size());

		const auto strings{ payload.subspan(header.strings_offset, header.strings_size) };
		mesh.strings.assign(reinterpret_cast<const char*>(strings.data()), strings.size());

		for (const MeshSubmesh& submesh : mesh.submeshes)
		{
			if (submesh.lod_count == 0 || submesh.lod_count > MESH_MAX_LODS || submesh.material_index >= std::max(header.material_count, 1u))
			{
				return make_error(ErrorCode::CORRUPTED_FILE, "invalid submesh");
			}

			for (u32 lod{}; lod < submesh.lod_count; ++lod)
			{
				const MeshLod& range{ submesh.lods[lod] };
				if (range.index_offset > index_count || index_count - range.index_offset < range.index_count)
				{
					return make_error(ErrorCode::CORRUPTED_FILE, "submesh index range out of bounds");
				}
			}
		}

		const auto check_indices{ [&](const auto* data) {
			return std::ranges::all_of(std::span{ data, index_count }, [&](auto index) { return index < vertex_count; });
		} };

		const bool indices_valid{ mesh.index32()
			? check_indices(reinterpret_cast<const u32*>(mesh.indices.data()))
			: check_indices(reinterpret_cast<const u16*>(mesh.indices.data())) };

		if (!indices_valid)
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "mesh index out of range");
		}

		return mesh;
	}
}
