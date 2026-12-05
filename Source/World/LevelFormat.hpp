#pragma once

#include "AssetRegistry.hpp"
#include "Guid.hpp"

#include <AssetSystem.hpp>

#include <Expected.hpp>

#include <DirectXMath.h>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Rhapsody::World
{
	inline constexpr u32 LEVEL_DOCUMENT_VERSION{ 1 };

	struct TransformData
	{
		DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4 rotation{ 0.0f, 0.0f, 0.0f, 1.0f };
		DirectX::XMFLOAT3 scale{ 1.0f, 1.0f, 1.0f };
	};

	struct EntityData
	{
		Guid                id{};
		std::string         name{};
		std::optional<Guid> parent{};
		TransformData       transform{};
		std::optional<Guid> mesh{};
	};

	struct LevelAssetEntry
	{
		Guid                                 guid{};
		AssetKind                            kind{ AssetKind::Mesh };
		std::string                          path{};
		std::optional<MeshImportSettings>    mesh{};
		std::optional<TextureImportSettings> texture{};
	};

	struct LevelDocument
	{
		u32                          version{ LEVEL_DOCUMENT_VERSION };
		std::string                  name{};
		std::vector<EntityData>      entities{};
		std::vector<LevelAssetEntry> assets{};
	};

	[[nodiscard]] Result<LevelDocument>   read_level_json(const std::filesystem::path& file);
	[[nodiscard]] Status                  write_level_json(const std::filesystem::path& file, const LevelDocument& level);
	[[nodiscard]] Result<std::vector<std::byte>> encode_level_beve(const LevelDocument& level);
	[[nodiscard]] Result<LevelDocument>   decode_level_beve(std::span<const std::byte> bytes);

	[[nodiscard]] Status validate_level(const LevelDocument& level, const AssetRegistry* registry);

	[[nodiscard]] Result<Assets::CookResult> cook_level(const Assets::LevelRequest& request, const std::filesystem::path& asset_root);
}
