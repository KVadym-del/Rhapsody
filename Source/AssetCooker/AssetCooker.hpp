#pragma once

#include <AssetSystem.hpp>

#include <Expected.hpp>

#include <filesystem>
#include <memory>
#include <vector>

namespace Rhapsody::AssetCooker
{
	enum class CookQuality : u8
	{
		Fast,  // quick BC7 / BC6H modes — for on-demand cooking while developing
		High,  // full BC mode search — for shipping packs (much slower)
	};

	struct AssetCookerDesc
	{
		std::filesystem::path              asset_root{};
		std::filesystem::path              shader_root{};
		std::vector<std::filesystem::path> shader_include_dirs{};
		CookQuality                        quality{ CookQuality::Fast };
	};

	[[nodiscard]] Result<std::shared_ptr<Assets::IAssetCooker>> create_asset_cooker(const AssetCookerDesc& desc);
}
