#pragma once

#include "AssetFormat.hpp"
#include "Hash.hpp"

#include <Expected.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Rhapsody::Assets
{
	// =========================================================================================
	// Shaders
	// =========================================================================================

	struct VkBindingShifts
	{
		u32 sampler{ 0 };
		u32 texture{ 128 };
		u32 constant_buffer{ 32 };
		u32 storage{ 64 };
	};

	struct ShaderDefine
	{
		std::string name{};
		std::string value{ "1" };
	};

	struct ShaderRequest
	{
		std::string               path{};
		std::string               entry_point{ "main" };
		ShaderStage               stage{ ShaderStage::Unknown };
		ShaderTarget              target{ ShaderTarget::DXIL };
		std::vector<ShaderDefine> defines{};
		u8                        shader_model_major{ 6 };  // DXIL / SPIR-V; DXBC always uses 5_0
		u8                        shader_model_minor{ 0 };
		VkBindingShifts           vk_shifts{};
		bool                      debug_info{ false };      // PDB data embedded (PIX / RenderDoc source view)
		bool                      optimize{ true };

		[[nodiscard]] ShaderStage resolved_stage() const noexcept;
		[[nodiscard]] Hash128     id() const;
	};

	[[nodiscard]] ShaderStage infer_shader_stage(std::string_view path) noexcept;
	[[nodiscard]] std::string_view to_string(ShaderStage stage) noexcept;
	[[nodiscard]] std::string_view to_string(ShaderTarget target) noexcept;

	struct ShaderBinary
	{
		ShaderStage     stage{};
		ShaderTarget    target{};
		std::string     entry_point{};
		std::vector<std::byte> bytecode{};
	};

	// =========================================================================================
	// Textures
	// =========================================================================================

	enum class TextureUsage : u8
	{
		ColorSRGB = 0, // albedo / emissive              -> BC7 sRGB
		ColorLinear,   // linear RGBA data               -> BC7
		Normal,        // tangent-space normal map (RG)  -> BC5, renormalised mips
		Mask,          // single channel (R)             -> BC4
		Packed,        // packed channels (glTF ORM)     -> BC7 linear
		HDR,           // HDR color                      -> BC6H
		Uncompressed,  // RGBA8, for UI / pixel art
	};

	struct TextureRequest
	{
		std::string  path{};
		TextureUsage usage{ TextureUsage::ColorSRGB };
		bool         generate_mips{ true };
		Hash128      guid{};

		[[nodiscard]] Hash128 id() const;
	};

	[[nodiscard]] std::string_view to_string(TextureUsage usage) noexcept;
	[[nodiscard]] TextureUsage default_usage(TextureSlot slot) noexcept;

	struct TextureData
	{
		TextureHeader                   header{};
		std::vector<TextureSubresource> subresources{};
		std::vector<std::byte>          payload{};

		[[nodiscard]] std::span<const std::byte> subresource_bytes(u32 index) const noexcept;
		[[nodiscard]] const TextureSubresource& subresource(u32 layer, u32 mip) const noexcept
		{
			return subresources[usize{ layer } * header.mip_count + mip];
		}
	};

	// =========================================================================================
	// Meshes
	// =========================================================================================

	struct MeshRequest
	{
		std::string path{};
		bool        generate_lods{ true };
		Hash128     guid{};

		[[nodiscard]] Hash128 id() const;
	};

	// =========================================================================================
	// Levels — the payload is opaque here (BEVE); Source/World decodes it.
	// =========================================================================================

	struct LevelRequest
	{
		std::string path{};

		[[nodiscard]] Hash128 id() const;
	};

	struct MeshData
	{
		MeshHeader                header{};
		std::vector<std::byte>    positions{};
		std::vector<std::byte>    attributes{};
		std::vector<std::byte>    indices{};
		std::vector<MeshSubmesh>  submeshes{};
		std::vector<MeshMaterial> materials{};
		std::string               strings{};

		[[nodiscard]] bool             index32() const noexcept { return has_flag(header.flags, MeshFlags::Index32); }
		[[nodiscard]] std::string_view string(u32 offset) const noexcept;
		[[nodiscard]] TextureRequest   texture_request(const MeshMaterial& material, TextureSlot slot) const;
	};

	using AnyRequest = std::variant<ShaderRequest, TextureRequest, MeshRequest, LevelRequest>;

	[[nodiscard]] Hash128                   request_id(const AnyRequest& request);
	[[nodiscard]] std::string               to_record_line(const AnyRequest& request);
	[[nodiscard]] std::optional<AnyRequest> parse_record_line(std::string_view line);

	// =========================================================================================
	// Payload (de)serialisation
	// =========================================================================================

	[[nodiscard]] std::vector<std::byte> write_shader_payload(ShaderStage stage, ShaderTarget target, std::string_view entry_point, std::span<const std::byte> bytecode);
	[[nodiscard]] Result<ShaderBinary> read_shader_payload(std::span<const std::byte> payload);

	[[nodiscard]] std::vector<std::byte> write_texture_payload(TextureHeader header, std::span<const TextureSubresource> subresources, std::span<const std::byte> data);
	[[nodiscard]] Result<TextureData> read_texture_payload(std::vector<std::byte> payload);

	struct MeshPayloadDesc
	{
		MeshHeader                       header{};
		std::span<const std::byte>       positions{};
		std::span<const std::byte>       attributes{};
		std::span<const std::byte>       indices{};
		std::span<const MeshSubmesh>     submeshes{};
		std::span<const MeshMaterial>    materials{};
		std::string_view                 strings{};
	};

	[[nodiscard]] std::vector<std::byte> write_mesh_payload(const MeshPayloadDesc& desc);
	[[nodiscard]] Result<MeshData> read_mesh_payload(std::span<const std::byte> payload);
}
