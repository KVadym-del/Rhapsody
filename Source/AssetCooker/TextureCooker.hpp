#pragma once

#include <AssetSystem.hpp>
#include <AssetTypes.hpp>

#include <Expected.hpp>

#include <filesystem>

namespace Rhapsody::AssetCooker
{
	struct TextureCookSettings
	{
		bool high_quality{ false }; // full BC6H/BC7 mode search (slow) instead of the quick encoders
	};

	[[nodiscard]] Result<Assets::CookResult> cook_texture(
		const Assets::TextureRequest& request,
		const std::filesystem::path&  asset_root,
		const TextureCookSettings&    settings
	);
}
