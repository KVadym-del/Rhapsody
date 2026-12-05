#pragma once

#include "Hash.hpp"

#include <Types.hpp>

#include <DirectXMath.h>

#include <cstddef>
#include <type_traits>

namespace Rhapsody::Assets
{
	[[nodiscard]] constexpr u32 make_fourcc(char a, char b, char c, char d) noexcept
	{
		return static_cast<u32>(static_cast<u8>(a)) | (static_cast<u32>(static_cast<u8>(b)) << 8) |
			(static_cast<u32>(static_cast<u8>(c)) << 16) | (static_cast<u32>(static_cast<u8>(d)) << 24);
	}

	enum class AssetType : u16
	{
		Unknown = 0,
		Shader  = 1,
		Texture = 2,
		Mesh    = 3,
		Level   = 4,
	};

	inline constexpr u16 LEVEL_FORMAT_VERSION{ 1 };

	enum class Codec : u16
	{
		None = 0,
		Zstd = 1,
	};

	// =========================================================================================
	// Blob
	// =========================================================================================

	inline constexpr u32 BLOB_MAGIC{ make_fourcc('R', 'H', 'A', 'S') };
	inline constexpr u16 BLOB_FORMAT_VERSION{ 1 };

	struct BlobHeader
	{
		u32       magic{ BLOB_MAGIC };
		u16       format_version{ BLOB_FORMAT_VERSION };
		AssetType type{ AssetType::Unknown };
		u16       type_version{};
		Codec     codec{ Codec::None };
		u32       reserved{};
		Hash128   asset_id{};
		Hash128   payload_hash{};
		u64       stored_size{};
		u64       payload_size{};
	};

	static_assert(sizeof(BlobHeader) == 64 && std::is_trivially_copyable_v<BlobHeader>);

	// =========================================================================================
	// Shader
	// =========================================================================================

	inline constexpr u16 SHADER_FORMAT_VERSION{ 1 };

	enum class ShaderStage : u8
	{
		Unknown = 0,
		Vertex,
		Fragment,
		Compute,
		Geometry,
		TessControl,
		TessEvaluation,
		Mesh,
		Task,
	};

	enum class ShaderTarget : u8
	{
		DXBC  = 0,
		DXIL  = 1,
		SPIRV = 2,
	};

	struct ShaderHeader
	{
		ShaderStage  stage{};
		ShaderTarget target{};
		u16          reserved0{};
		u32          entry_point_offset{};   // NUL-terminated UTF-8 string
		u32          entry_point_size{};     // without the NUL
		u32          bytecode_offset{};
		u64          bytecode_size{};
	};

	static_assert(sizeof(ShaderHeader) == 24 && std::is_trivially_copyable_v<ShaderHeader>);

	// =========================================================================================
	// Texture
	// =========================================================================================

	inline constexpr u16 TEXTURE_FORMAT_VERSION{ 1 };

	enum class TextureDimension : u8
	{
		Texture1D = 1,
		Texture2D = 2,
		Texture3D = 3,
	};

	enum class TextureFlags : u8
	{
		None    = 0,
		Cubemap = 1 << 0,
		SRGB    = 1 << 1,
	};

	struct TextureHeader
	{
		u32              dxgi_format{};      // DXGI_FORMAT (convert with nriConvertDXGIFormatToNRI)
		u32              width{};
		u32              height{};
		u32              depth{};
		u16              mip_count{};
		u16              array_size{};
		TextureDimension dimension{ TextureDimension::Texture2D };
		TextureFlags     flags{ TextureFlags::None };
		u16              reserved0{};
		u32              subresource_count{};
		u32              subresources_offset{};
		u32              data_offset{};
		u32              reserved1{};
		u64              data_size{};
	};

	static_assert(sizeof(TextureHeader) == 48 && std::is_trivially_copyable_v<TextureHeader>);

	struct TextureSubresource
	{
		u64 offset{};       // relative to TextureHeader::data_offset
		u64 size{};         // slice_pitch * depth
		u32 row_pitch{};
		u32 slice_pitch{};
		u32 width{};
		u32 height{};
		u32 depth{};
		u32 reserved{};
	};

	static_assert(sizeof(TextureSubresource) == 40 && std::is_trivially_copyable_v<TextureSubresource>);

	// =========================================================================================
	// Mesh
	// =========================================================================================

	inline constexpr u16 MESH_FORMAT_VERSION{ 1 };

	inline constexpr u32 MESH_POSITION_STRIDE{ 8 };
	inline constexpr u32 MESH_ATTRIBUTE_STRIDE{ 12 };
	inline constexpr u32 MESH_ATTRIBUTE_STRIDE_WITH_COLOR{ 16 };
	inline constexpr u32 MESH_MAX_LODS{ 4 };

	enum class MeshFlags : u32
	{
		None         = 0,
		VertexColors = 1 << 0,
		Index32      = 1 << 1,
	};

	enum class MeshEncoding : u32
	{
		Raw = 0,
		Meshopt = 1,
	};

	struct MeshHeader
	{
		u32          vertex_count{};
		u32          index_count{};          // all LODs of all submeshes
		u32          submesh_count{};
		u32          material_count{};
		MeshFlags    flags{ MeshFlags::None };
		MeshEncoding encoding{ MeshEncoding::Raw };
		u32          position_stride{ MESH_POSITION_STRIDE };
		u32          attribute_stride{ MESH_ATTRIBUTE_STRIDE };

		DirectX::XMFLOAT3 position_scale{ 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT3 position_offset{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT2 uv_scale{ 1.0f, 1.0f };
		DirectX::XMFLOAT2 uv_offset{ 0.0f, 0.0f };
		DirectX::XMFLOAT3 bounds_min{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 bounds_max{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4 bounding_sphere{ 0.0f, 0.0f, 0.0f, 0.0f }; // xyz center, w radius

		u32          positions_offset{};
		u32          positions_size{};
		u32          attributes_offset{};
		u32          attributes_size{};
		u32          indices_offset{};
		u32          indices_size{};
		u32          submeshes_offset{};
		u32          materials_offset{};
		u32          strings_offset{};
		u32          strings_size{};
	};

	static_assert(std::is_trivially_copyable_v<MeshHeader> && std::is_standard_layout_v<MeshHeader>);
	static_assert(offsetof(MeshHeader, position_scale) == 32);
	static_assert(offsetof(MeshHeader, position_offset) == 44);
	static_assert(offsetof(MeshHeader, uv_scale) == 56);
	static_assert(offsetof(MeshHeader, uv_offset) == 64);
	static_assert(offsetof(MeshHeader, bounds_min) == 72);
	static_assert(offsetof(MeshHeader, bounds_max) == 84);
	static_assert(offsetof(MeshHeader, bounding_sphere) == 96);
	static_assert(offsetof(MeshHeader, positions_offset) == 112);
	static_assert(sizeof(MeshHeader) == 152);

	struct MeshLod
	{
		u32 index_offset{};
		u32 index_count{};
		f32 error{};
	};

	struct MeshSubmesh
	{
		u32     material_index{};
		u32     lod_count{};
		MeshLod           lods[MESH_MAX_LODS]{};
		DirectX::XMFLOAT3 bounds_min{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 bounds_max{ 0.0f, 0.0f, 0.0f };
	};

	static_assert(std::is_trivially_copyable_v<MeshSubmesh> && std::is_standard_layout_v<MeshSubmesh>);
	static_assert(offsetof(MeshSubmesh, bounds_min) == 56 && offsetof(MeshSubmesh, bounds_max) == 68);
	static_assert(sizeof(MeshSubmesh) == 80);

	enum class AlphaMode : u32
	{
		Opaque = 0,
		Mask   = 1,
		Blend  = 2,
	};

	enum class TextureSlot : u32
	{
		BaseColor         = 0,
		Normal            = 1,
		MetallicRoughness = 2, // glTF layout: G = roughness, B = metallic
		Occlusion         = 3, // R
		Emissive          = 4,

		Count
	};

	inline constexpr u32 TEXTURE_SLOT_COUNT{ static_cast<u32>(TextureSlot::Count) };
	inline constexpr u32 INVALID_STRING{ ~0u };

	struct MeshMaterial
	{
		u32       name{ INVALID_STRING };
		AlphaMode alpha_mode{ AlphaMode::Opaque };
		f32       alpha_cutoff{ 0.5f };
		u32       double_sided{};
		DirectX::XMFLOAT4 base_color_factor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT3 emissive_factor{ 0.0f, 0.0f, 0.0f };
		f32       metallic_factor{ 1.0f };
		f32       roughness_factor{ 1.0f };
		f32       normal_scale{ 1.0f };
		f32       occlusion_strength{ 1.0f };
		u32       reserved{};
		u32       textures[TEXTURE_SLOT_COUNT]{ INVALID_STRING, INVALID_STRING, INVALID_STRING, INVALID_STRING, INVALID_STRING };
	};

	static_assert(std::is_trivially_copyable_v<MeshMaterial> && std::is_standard_layout_v<MeshMaterial>);
	static_assert(offsetof(MeshMaterial, base_color_factor) == 16 && offsetof(MeshMaterial, emissive_factor) == 32);
	static_assert(offsetof(MeshMaterial, metallic_factor) == 44 && offsetof(MeshMaterial, textures) == 64);
	static_assert(sizeof(MeshMaterial) == 84);

	// =========================================================================================
	// Pack
	// =========================================================================================

	inline constexpr u32 PACK_MAGIC{ make_fourcc('R', 'H', 'P', 'K') };
	inline constexpr u32 PACK_FORMAT_VERSION{ 1 };
	inline constexpr u64 PACK_BLOB_ALIGNMENT{ 256 };

	struct PackHeader
	{
		u32 magic{ PACK_MAGIC };
		u32 format_version{ PACK_FORMAT_VERSION };
		u32 entry_count{};
		u32 reserved{};
		u64 toc_offset{};
		u64 toc_size{};
	};

	static_assert(sizeof(PackHeader) == 32 && std::is_trivially_copyable_v<PackHeader>);

	struct PackEntry
	{
		Hash128   asset_id{};
		u64       offset{};
		u64       size{};
		AssetType type{};
		u16       reserved0{};
		u32       reserved1{};
		u64       reserved2{};
	};

	static_assert(sizeof(PackEntry) == 48 && std::is_trivially_copyable_v<PackEntry>);

	template <typename E> requires std::is_enum_v<E>
	[[nodiscard]] constexpr bool has_flag(E value, E flag) noexcept
	{
		using U = std::underlying_type_t<E>;
		return (static_cast<U>(value) & static_cast<U>(flag)) != 0;
	}

	[[nodiscard]] constexpr TextureFlags operator|(TextureFlags a, TextureFlags b) noexcept
	{
		return static_cast<TextureFlags>(static_cast<u8>(a) | static_cast<u8>(b));
	}

	[[nodiscard]] constexpr MeshFlags operator|(MeshFlags a, MeshFlags b) noexcept
	{
		return static_cast<MeshFlags>(static_cast<u32>(a) | static_cast<u32>(b));
	}
}
