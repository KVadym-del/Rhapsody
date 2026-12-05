#include "Paths.hpp"
#include "Log.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#else
#include <pwd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>
#include <vector>
#endif

namespace Rhapsody::Paths
{
	namespace
	{
		[[nodiscard]] std::string_view to_string(UserFolder folder) noexcept
		{
			switch (folder)
			{
				case UserFolder::Documents: return "documents";
				case UserFolder::Config:    return "config";
				case UserFolder::Data:      return "data";
				case UserFolder::Cache:     return "cache";
			}
			return "?";
		}

#if defined(_WIN32)
		[[nodiscard]] Result<std::filesystem::path> known_folder(const KNOWNFOLDERID& id, UserFolder folder)
		{
			PWSTR raw{};
			const HRESULT result{ ::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw) };

			std::filesystem::path path{ SUCCEEDED(result) && raw ? std::filesystem::path{ raw } : std::filesystem::path{} };
			::CoTaskMemFree(raw);

			if (FAILED(result))
			{
				return make_error_fmt(
					ErrorCode::USER_FOLDER_NOT_FOUND,
					std::error_code{ static_cast<i32>(result), std::system_category() },
					"cannot find the user's {} folder",
					to_string(folder)
				);
			}

			return path;
		}
#else
		[[nodiscard]] std::optional<std::filesystem::path> absolute_env(const char* name)
		{
			const char* value{ std::getenv(name) };
			if (!value || !*value)
			{
				return std::nullopt;
			}

			std::filesystem::path path{ value };
			return path.is_absolute() ? std::optional{ std::move(path) } : std::nullopt;
		}

		[[nodiscard]] Result<std::filesystem::path> home()
		{
			if (auto path{ absolute_env("HOME") })
			{
				return *path;
			}

			const long hint{ ::sysconf(_SC_GETPW_R_SIZE_MAX) };
			std::vector<char> buffer(hint > 0 ? static_cast<usize>(hint) : 16384);

			passwd  entry{};
			passwd* found{};
			const int error{ ::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found) };

			if (error != 0 || !found || !found->pw_dir || !*found->pw_dir)
			{
				return make_error(ErrorCode::USER_FOLDER_NOT_FOUND, std::error_code{ error ? error : ENOENT, std::generic_category() }, "cannot find the user's home folder");
			}

			return std::filesystem::path{ found->pw_dir };
		}

#if !defined(__APPLE__)
		[[nodiscard]] Result<std::filesystem::path> xdg_base(const char* variable, const char* fallback)
		{
			if (auto path{ absolute_env(variable) })
			{
				return *path;
			}

			RH_TRY_QUIET(const std::filesystem::path home_path, home());
			return home_path / fallback;
		}

		[[nodiscard]] Result<std::filesystem::path> xdg_documents()
		{
			RH_TRY_QUIET(const std::filesystem::path home_path, home());
			RH_TRY_QUIET(const std::filesystem::path config, xdg_base("XDG_CONFIG_HOME", ".config"));

			constexpr std::string_view KEY{ "XDG_DOCUMENTS_DIR=" };

			std::ifstream file{ config / "user-dirs.dirs" };
			for (std::string line{}; std::getline(file, line);)
			{
				std::string_view text{ line };
				while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
				{
					text.remove_prefix(1);
				}
				while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
				{
					text.remove_suffix(1);
				}

				if (!text.starts_with(KEY))
				{
					continue;
				}

				text.remove_prefix(KEY.size());
				if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
				{
					text = text.substr(1, text.size() - 2);
				}

				if (text.starts_with("$HOME"))
				{
					text.remove_prefix(5);
					while (text.starts_with('/'))
					{
						text.remove_prefix(1);
					}
					return text.empty() ? home_path : home_path / std::filesystem::path{ text };
				}

				if (text.starts_with('/'))
				{
					return std::filesystem::path{ text };
				}
			}

			return home_path / "Documents";
		}
#endif
#endif
	}

	Result<std::filesystem::path> user_folder(UserFolder folder)
	{
#if defined(_WIN32)
		switch (folder)
		{
			case UserFolder::Documents: return known_folder(FOLDERID_Documents, folder);
			case UserFolder::Config:    return known_folder(FOLDERID_RoamingAppData, folder);
			case UserFolder::Data:      return known_folder(FOLDERID_LocalAppData, folder);
			case UserFolder::Cache:     return known_folder(FOLDERID_LocalAppData, folder);
		}
#elif defined(__APPLE__)
		RH_TRY_QUIET(const std::filesystem::path home_path, home());
		switch (folder)
		{
			case UserFolder::Documents: return home_path / "Documents";
			case UserFolder::Config:    return home_path / "Library" / "Application Support";
			case UserFolder::Data:      return home_path / "Library" / "Application Support";
			case UserFolder::Cache:     return home_path / "Library" / "Caches";
		}
#else
		switch (folder)
		{
			case UserFolder::Documents: return xdg_documents();
			case UserFolder::Config:    return xdg_base("XDG_CONFIG_HOME", ".config");
			case UserFolder::Data:      return xdg_base("XDG_DATA_HOME", ".local/share");
			case UserFolder::Cache:     return xdg_base("XDG_CACHE_HOME", ".cache");
		}
#endif
		return make_error_fmt(ErrorCode::INVALID_ARGUMENT, "unknown user folder {}", static_cast<u32>(folder));
	}

	Result<std::filesystem::path> settings_directory(std::string_view game)
	{
		const std::filesystem::path name{ std::u8string{ game.begin(), game.end() } };

#if defined(_WIN32)
		RH_TRY_QUIET(const std::filesystem::path documents, user_folder(UserFolder::Documents));
		return documents / "My Games" / name;
#else
		RH_TRY_QUIET(const std::filesystem::path config, user_folder(UserFolder::Config));
		return config / name;
#endif
	}
}
