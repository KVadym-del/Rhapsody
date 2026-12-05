#pragma once

#include "Expected.hpp"

#include <filesystem>
#include <string_view>

namespace Rhapsody::Paths
{
	enum class UserFolder : u8
	{
		Documents, // Windows: FOLDERID_Documents (follows OneDrive / folder redirection)
		           // Linux:   XDG_DOCUMENTS_DIR from user-dirs.dirs (localised), else ~/Documents
		Config,    // Windows: FOLDERID_RoamingAppData   Linux: $XDG_CONFIG_HOME (~/.config)       macOS: ~/Library/Application Support
		Data,      // Windows: FOLDERID_LocalAppData     Linux: $XDG_DATA_HOME (~/.local/share)    macOS: ~/Library/Application Support
		Cache,     // Windows: FOLDERID_LocalAppData     Linux: $XDG_CACHE_HOME (~/.cache)         macOS: ~/Library/Caches
	};

	[[nodiscard]] Result<std::filesystem::path> user_folder(UserFolder folder);

	// Windows: Documents/My Games/<game>    Linux: $XDG_CONFIG_HOME/<game>
	[[nodiscard]] Result<std::filesystem::path> settings_directory(std::string_view game);
}
