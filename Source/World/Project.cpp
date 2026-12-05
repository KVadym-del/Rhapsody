#include "Project.hpp"
#include "Serialization.hpp"

#include <FileIO.hpp>
#include <FastIO.hpp>
#include <Log.hpp>

#include <string_view>
#include <system_error>
#include <utility>

namespace Rhapsody::World
{
	namespace
	{
		using Log::Category;

		constexpr u32 PROJECT_VERSION{ 1 };

		[[nodiscard]] bool has_content(const std::filesystem::path& file)
		{
			std::error_code error{};
			if (!std::filesystem::is_regular_file(file, error))
			{
				return false;
			}

			const auto size{ std::filesystem::file_size(file, error) };
			return !error && size > 0;
		}

		[[nodiscard]] Status validate(const ProjectSettings& settings)
		{
			if (settings.name.find_first_not_of(" \t") == std::string::npos)
			{
				return make_error(ErrorCode::PROJECT_CREATE_FAILED, "project name is empty");
			}

			const std::pair<std::string_view, const std::string*> folders[]{
				{ "asset_root", &settings.asset_root },
				{ "shader_root", &settings.shader_root },
				{ "cache_directory", &settings.cache_directory },
			};

			for (const auto& [key, value] : folders)
			{
				if (value->empty())
				{
					return make_error_fmt(ErrorCode::PROJECT_CREATE_FAILED, "{} is empty", key);
				}
			}

			for (const std::string& pack : settings.packs)
			{
				if (pack.empty())
				{
					return make_error(ErrorCode::PROJECT_CREATE_FAILED, "packs has an empty entry");
				}
			}

			return success();
		}

		[[nodiscard]] Status make_directory(const std::filesystem::path& directory)
		{
			std::error_code error{};
			std::filesystem::create_directories(directory, error);
			if (error)
			{
				return make_error_fmt(ErrorCode::PROJECT_CREATE_FAILED, error, "cannot create folder '{}'", directory.string());
			}
			return success();
		}

		[[nodiscard]] bool is_shader_source(const std::filesystem::path& file)
		{
			const std::filesystem::path extension{ file.extension() };
			return extension == ".hlsl" || extension == ".hlsli";
		}

		[[nodiscard]] Result<u32> copy_shader_template(const std::filesystem::path& from, const std::filesystem::path& to)
		{
			std::error_code error{};
			if (!std::filesystem::is_directory(from, error))
			{
				return make_error_fmt(ErrorCode::PROJECT_CREATE_FAILED, error, "shader template '{}' is not a folder", from.string());
			}

			if (std::filesystem::equivalent(from, to, error))
			{
				return 0u;
			}
			error.clear();

			u32 copied{};
			std::filesystem::recursive_directory_iterator it{ from, error };
			for (; !error && it != std::filesystem::recursive_directory_iterator{}; it.increment(error))
			{
				const std::filesystem::path& source{ it->path() };
				if (!it->is_regular_file(error) || !is_shader_source(source))
				{
					continue;
				}

				const std::filesystem::path target{ to / source.lexically_relative(from) };
				if (std::filesystem::exists(target, error) || error)
				{
					continue;
				}

				std::filesystem::create_directories(target.parent_path(), error);
				if (!error && std::filesystem::copy_file(source, target, error))
				{
					++copied;
				}
			}

			if (error)
			{
				return make_error_fmt(ErrorCode::PROJECT_CREATE_FAILED, error, "cannot copy shaders from '{}' to '{}'", from.string(), to.string());
			}

			return copied;
		}
	}

	Result<Project> Project::load(const std::filesystem::path& file)
	{
		auto bytes{ FastIO::read(file) };
		if (!bytes)
		{
			return make_error_fmt(ErrorCode::PROJECT_LOAD_FAILED, bytes.error().cause(), "cannot read project '{}'", file.string());
		}

		RH_TRY_QUIET(ProjectSettings settings, Detail::parse_json<ProjectSettings>(
			bytes->text(),
			file.string(),
			ErrorCode::PROJECT_LOAD_FAILED
		));

		if (settings.version > PROJECT_VERSION)
		{
			return make_error_fmt(ErrorCode::PROJECT_LOAD_FAILED, "'{}' is project format v{}, this build understands up to v{}", file.string(), settings.version, PROJECT_VERSION);
		}

		std::error_code error{};

		Project project{};
		project.m_file = std::filesystem::absolute(file, error).lexically_normal();
		project.m_directory = project.m_file.parent_path();
		project.m_settings = std::move(settings);

		RH_LOG_INFO(Category::Core, "project '{}' loaded from '{}'", project.m_settings.name, project.m_file.string());
		return project;
	}

	Result<Project> Project::create(const ProjectSetup& setup)
	{
		RH_CHECK_QUIET(validate(setup.settings));

		std::error_code error{};

		Project project{};
		project.m_file = std::filesystem::absolute(project_file_path(setup.location), error).lexically_normal();
		if (error)
		{
			return make_error_fmt(ErrorCode::PROJECT_CREATE_FAILED, error, "cannot resolve project path '{}'", setup.location.string());
		}

		project.m_directory = project.m_file.parent_path();
		project.m_settings = setup.settings;
		project.m_settings.version = PROJECT_VERSION;

		if (std::filesystem::is_directory(project.m_file, error))
		{
			return make_error_fmt(ErrorCode::PROJECT_CREATE_FAILED, "'{}' is a folder", project.m_file.string());
		}

		if (!setup.overwrite && has_content(project.m_file))
		{
			return make_error_fmt(ErrorCode::PROJECT_CREATE_FAILED, "'{}' already exists; set overwrite (--force) to replace it", project.m_file.string());
		}

		if (setup.create_directories)
		{
			RH_CHECK_QUIET(make_directory(project.m_directory));
			RH_CHECK_QUIET(make_directory(project.asset_root()));
			RH_CHECK_QUIET(make_directory(project.shader_root()));
			RH_CHECK_QUIET(make_directory(project.cache_directory()));
		}

		if (!setup.shader_template.empty())
		{
			RH_TRY_QUIET(const u32 copied, copy_shader_template(setup.shader_template, project.shader_root()));
			if (copied > 0)
			{
				RH_LOG_INFO(Category::Core, "copied {} shader file(s) from '{}'", copied, setup.shader_template.string());
			}
		}

		RH_CHECK_QUIET(project.save());

		RH_LOG_INFO(Category::Core, "project '{}' created at '{}'", project.m_settings.name, project.m_file.string());
		return project;
	}

	Result<Project> Project::load_or_create(const std::filesystem::path& file, ProjectSetup setup)
	{
		if (has_content(file))
		{
			return load(file);
		}

		RH_LOG_INFO(Category::Core, "no project at '{}', creating one", file.string());
		setup.location = file;
		return create(setup);
	}

	Status Project::save() const
	{
		RH_TRY_QUIET(const std::string text, Detail::to_json(m_settings, ErrorCode::PROJECT_LOAD_FAILED));
		return FastIO::write_atomic(m_file, text);
	}

	std::filesystem::path Project::resolve(const std::string& path) const
	{
		const std::filesystem::path value{ std::u8string{ path.begin(), path.end() } };
		return (value.is_absolute() ? value : m_directory / value).lexically_normal();
	}

	std::filesystem::path Project::asset_root() const { return resolve(m_settings.asset_root); }
	std::filesystem::path Project::shader_root() const { return resolve(m_settings.shader_root); }
	std::filesystem::path Project::cache_directory() const { return resolve(m_settings.cache_directory); }

	std::filesystem::path project_file_path(const std::filesystem::path& location)
	{
		std::error_code error{};
		const std::filesystem::path base{ location.empty() ? std::filesystem::current_path(error) : location };
		return base.extension() == std::filesystem::path{ PROJECT_FILE_EXTENSION } ? base : base / PROJECT_FILE_NAME;
	}

	std::filesystem::path find_project_file(const std::filesystem::path& fallback)
	{
		std::error_code error{};
		const std::filesystem::path local{ std::filesystem::current_path(error) / PROJECT_FILE_NAME };
		return !error && std::filesystem::is_regular_file(local, error) ? local : fallback;
	}

	Result<std::unique_ptr<Assets::AssetSystem>> create_asset_system(const Project& project, std::shared_ptr<Assets::IAssetCooker> cooker)
	{
		const ProjectSettings& settings{ project.settings() };
		const std::filesystem::path cache{ project.cache_directory() };

		if (!settings.cook_on_demand)
		{
			cooker = nullptr;
		}

		std::vector<std::filesystem::path> packs{};
		if (cooker)
		{
			if (!settings.packs.empty())
			{
				RH_LOG_INFO(Category::Assets, "cook on demand is active, not mounting {} pack(s)", settings.packs.size());
			}
		}
		else
		{
			packs = project.packs();
		}

		return Assets::AssetSystem::create({
			.cache_directory = cache,
			.packs = std::move(packs),
			.cooker = std::move(cooker),
			.request_log = settings.record_requests ? cache / "requests.txt" : std::filesystem::path{},
		});
	}

	std::vector<std::filesystem::path> Project::packs() const
	{
		std::vector<std::filesystem::path> result{};
		for (const std::string& pack : m_settings.packs)
		{
			result.push_back(resolve(pack));
		}
		return result;
	}
}
