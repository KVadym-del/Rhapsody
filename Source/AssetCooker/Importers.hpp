#pragma once

#include <AssetFormat.hpp>
#include <AssetSystem.hpp>

#include <Expected.hpp>

#include <DirectXMath.h>

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace Rhapsody::AssetCooker
{
	struct ImportedPrimitive
	{
		std::vector<DirectX::XMFLOAT3> positions{};
		std::vector<DirectX::XMFLOAT3> normals{};
		std::vector<DirectX::XMFLOAT4> tangents{};
		std::vector<DirectX::XMFLOAT2> uvs{};
		std::vector<DirectX::XMFLOAT4> colors{};
		std::vector<u32>               indices{};
		u32                            material{};
	};

	struct ImportedMaterial
	{
		std::string                                          name{};
		Assets::MeshMaterial                                 factors{};
		std::array<std::string, Assets::TEXTURE_SLOT_COUNT>  textures{};
	};

	struct ImportedScene
	{
		std::vector<ImportedPrimitive>     primitives{};
		std::vector<ImportedMaterial>      materials{};
		std::vector<std::filesystem::path> dependencies{};
	};

	struct ImportContext
	{
		std::filesystem::path asset_root{};
	};

	[[nodiscard]] Result<ImportedScene> import_gltf(const std::filesystem::path& path, const ImportContext& context);
	[[nodiscard]] Result<ImportedScene> import_ufbx(const std::filesystem::path& path, const ImportContext& context);

	struct EmbeddedImage
	{
		std::vector<std::byte>             bytes{};
		std::string                        extension_hint{};
		std::vector<std::filesystem::path> dependencies{};
	};

	// "<container>#<index>": glTF image index or FBX texture index.
	[[nodiscard]] Result<EmbeddedImage> load_gltf_image(const std::filesystem::path& container, u32 image_index);
	[[nodiscard]] Result<EmbeddedImage> load_ufbx_texture(const std::filesystem::path& container, u32 texture_index);

	[[nodiscard]] std::string to_asset_path(const std::filesystem::path& file, const std::filesystem::path& asset_root);
}
