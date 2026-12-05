#pragma once

#include <AssetSystem.hpp>

#include <Expected.hpp>

#include <filesystem>
#include <memory>
#include <string_view>
#include <string>
#include <vector>

namespace Rhapsody::World
{
	struct ProjectSettings
	{
		u32                      version{ 1 };
		std::string              name{ "Project" };
		std::string              asset_root{ "Assets" };
		std::string              shader_root{ "Shaders" };
		std::string              cache_directory{ "Cache" };
		std::vector<std::string> packs{ "Data.rhpak" };
		std::string              startup_level{};
		bool                     cook_on_demand{ true };
		bool                     record_requests{ false };
	};

	inline constexpr std::string_view PROJECT_FILE_NAME{ "Game.rhproject" };
	inline constexpr std::string_view PROJECT_FILE_EXTENSION{ ".rhproject" };

	struct ProjectSetup
	{
		std::filesystem::path location{};
		ProjectSettings       settings{};
		bool                  create_directories{ true };
		std::filesystem::path shader_template{};
		bool                  overwrite{ false };
	};

	class Project
	{
	public:
		[[nodiscard]] static Result<Project> load(const std::filesystem::path& file);

		[[nodiscard]] static Result<Project> create(const ProjectSetup& setup = {});

		[[nodiscard]] static Result<Project> load_or_create(const std::filesystem::path& file, ProjectSetup setup = {});

		[[nodiscard]] Status save() const;

		[[nodiscard]] const ProjectSettings&       settings() const noexcept { return m_settings; }
		[[nodiscard]] ProjectSettings&             settings() noexcept { return m_settings; }
		[[nodiscard]] const std::filesystem::path& file() const noexcept { return m_file; }
		[[nodiscard]] const std::filesystem::path& directory() const noexcept { return m_directory; }

		[[nodiscard]] std::filesystem::path              asset_root() const;
		[[nodiscard]] std::filesystem::path              shader_root() const;
		[[nodiscard]] std::filesystem::path              cache_directory() const;
		[[nodiscard]] std::vector<std::filesystem::path> packs() const;

	private:
		[[nodiscard]] std::filesystem::path resolve(const std::string& path) const;

		std::filesystem::path m_file{};
		std::filesystem::path m_directory{};
		ProjectSettings       m_settings{};
	};

	[[nodiscard]] std::filesystem::path project_file_path(const std::filesystem::path& location);

	[[nodiscard]] std::filesystem::path find_project_file(const std::filesystem::path& fallback);

	[[nodiscard]] Result<std::unique_ptr<Assets::AssetSystem>> create_asset_system(
		const Project& project,
		std::shared_ptr<Assets::IAssetCooker> cooker
	);
}
