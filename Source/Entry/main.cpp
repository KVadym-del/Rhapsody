#include <Log.hpp>
#include <Window.hpp>
#include <Expected.hpp>
#include <Config.hpp>
#include <Paths.hpp>
#include <Renderer.hpp>
#include <Editor.hpp>

#include <AssetRegistry.hpp>
#include <AssetSystem.hpp>
#include <Project.hpp>
#include <SceneGraph.hpp>

#if defined(RHAPSODY_WITH_ASSET_COOKER)
#include <AssetCooker.hpp>
#endif

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#if defined(RHAPSODY_USE_MIMALLOC)
#include <mimalloc-new-delete.h>
#endif

namespace
{
	using namespace Rhapsody;
	using Log::Category;

	constexpr std::string_view GAME_NAME{ "Rhapsody" };

	[[nodiscard]] std::filesystem::path config_file()
	{
		auto directory{ Paths::settings_directory(GAME_NAME) };
		if (!directory)
		{
			RH_LOG_WARN(Category::Core, "no per-user settings folder, using config.toml in the working directory: {}", directory.error());
			return "config.toml";
		}

		return *directory / "config.toml";
	}

	[[nodiscard]] Result<std::string> log_file()
	{
		RH_TRY_QUIET(const std::filesystem::path data, Paths::user_folder(Paths::UserFolder::Data));
		const std::filesystem::path file{ data / GAME_NAME / "Logs" / "rhapsody.log" };

		try
		{
			return file.string();
		}
		catch (const std::exception&)
		{
			return make_error(ErrorCode::USER_FOLDER_NOT_FOUND, "the per-user data folder has characters the system code page cannot hold");
		}
	}

	constexpr std::string_view USAGE{
		"Usage: Rhapsody_Entry [options]\n"
		"\n"
		"With no options, opens Game.rhproject from the working directory (or the engine's default project),\n"
		"creating the default project there if it does not exist yet.\n"
		"\n"
		"  --project <file|dir>      open this project; created with the settings below if missing\n"
		"  --new-project [file|dir]  create a new project (default: Game.rhproject in the working directory)\n"
		"  --create-only             with --new-project: exit after creating instead of running\n"
		"  --force                   with --new-project: replace an existing project file\n"
		"\n"
		"Project settings, used whenever a project is created (anything not given keeps its default):\n"
		"  --name <name>             display name                         (default: Project)\n"
		"  --asset-root <dir>        source assets, relative to project   (default: Assets)\n"
		"  --shader-root <dir>       shader sources                       (default: Shaders)\n"
		"  --cache <dir>             derived-data cache                   (default: Cache)\n"
		"  --pack <file>             cooked pack to mount, repeatable     (default: Data.rhpak)\n"
		"  --no-packs                mount no packs\n"
		"  --startup-level <path>    level to load at startup             (default: none)\n"
		"  --no-cook-on-demand       read only packs / cache, never cook from source\n"
		"  --record-requests         log every asset request to <cache>/requests.txt\n"
		"  --no-shader-template      do not copy the engine's shaders into the new project\n"
		"  --help                    show this text\n"
	};

	struct LaunchOptions
	{
		std::filesystem::path project{};
		World::ProjectSetup   setup{ .shader_template = RHAPSODY_ENGINE_SHADER_DIR };
		bool                  create{};
		bool                  create_only{};
		bool                  help{};
	};

	[[nodiscard]] Result<LaunchOptions> parse_arguments(int argc, char** argv)
	{
		LaunchOptions    options{};
		World::ProjectSettings& settings{ options.setup.settings };
		bool             packs_given{};

		const auto next{ [&](int& i, std::string_view flag) -> Result<std::string_view> {
			if (i + 1 >= argc || std::string_view{ argv[i + 1] }.starts_with("--"))
			{
				return make_error_fmt(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "{} needs a value", flag);
			}
			return std::string_view{ argv[++i] };
		} };

		for (int i{ 1 }; i < argc; ++i)
		{
			const std::string_view argument{ argv[i] };

			if (argument == "--help" || argument == "-h")
			{
				options.help = true;
			}
			else if (argument == "--project")
			{
				RH_TRY_QUIET(const auto v, next(i, argument));
				options.project = std::filesystem::path{ v };
			}
			else if (argument == "--new-project")
			{
				options.create = true;
				if (i + 1 < argc && !std::string_view{ argv[i + 1] }.starts_with("--"))
				{
					options.project = std::filesystem::path{ argv[++i] };
				}
			}
			else if (argument == "--create-only")        { options.create_only = true; }
			else if (argument == "--force")              { options.setup.overwrite = true; }
			else if (argument == "--name")               { RH_TRY_QUIET(const auto v, next(i, argument)); settings.name = v; }
			else if (argument == "--asset-root")         { RH_TRY_QUIET(const auto v, next(i, argument)); settings.asset_root = v; }
			else if (argument == "--shader-root")        { RH_TRY_QUIET(const auto v, next(i, argument)); settings.shader_root = v; }
			else if (argument == "--cache")              { RH_TRY_QUIET(const auto v, next(i, argument)); settings.cache_directory = v; }
			else if (argument == "--startup-level")      { RH_TRY_QUIET(const auto v, next(i, argument)); settings.startup_level = v; }
			else if (argument == "--no-cook-on-demand")  { settings.cook_on_demand = false; }
			else if (argument == "--record-requests")    { settings.record_requests = true; }
			else if (argument == "--no-shader-template") { options.setup.shader_template.clear(); }
			else if (argument == "--no-packs")           { settings.packs.clear(); packs_given = true; }
			else if (argument == "--pack")
			{
				RH_TRY_QUIET(const auto v, next(i, argument));
				if (!packs_given)
				{
					settings.packs.clear();
					packs_given = true;
				}
				settings.packs.emplace_back(v);
			}
			else
			{
				return make_error_fmt(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "unknown option '{}' (see --help)", argument);
			}
		}

		if ((options.create_only || options.setup.overwrite) && !options.create)
		{
			return make_error(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "--create-only and --force only apply to --new-project");
		}

		return options;
	}

	[[nodiscard]] Result<World::Project> open_project(const LaunchOptions& options)
	{
		if (options.create)
		{
			World::ProjectSetup setup{ options.setup };
			setup.location = options.project;
			return World::Project::create(setup);
		}

		const std::filesystem::path file{
			options.project.empty()
				? World::find_project_file(RHAPSODY_DEFAULT_PROJECT_FILE)
				: World::project_file_path(options.project)
		};

		return World::Project::load_or_create(file, options.setup);
	}

	[[nodiscard]] Result<std::unique_ptr<Assets::AssetSystem>> create_asset_system(const World::Project& project)
	{
		std::shared_ptr<Assets::IAssetCooker> cooker{};

#if defined(RHAPSODY_WITH_ASSET_COOKER)
		if (project.settings().cook_on_demand)
		{
			auto created{ AssetCooker::create_asset_cooker({
				.asset_root = project.asset_root(),
				.shader_root = project.shader_root(),
				.shader_include_dirs = { RHAPSODY_NRI_SHADER_INCLUDE_DIR },
				.quality = AssetCooker::CookQuality::Fast,
			}) };

			if (created)
			{
				cooker = std::move(*created);
			}
			else
			{
				RH_LOG_ERROR(Category::Assets, "asset cooker unavailable, using packs / cache only: {}", created.error());
			}
		}
#endif

		return World::create_asset_system(project, std::move(cooker));
	}

	[[nodiscard]] Status create_example_level(const World::Project& project)
	{
		const std::string& level_path{ project.settings().startup_level };

		RH_TRY_QUIET(World::AssetRegistry registry, World::AssetRegistry::open(project.asset_root()));
		if (level_path.empty() || std::filesystem::exists(registry.source_path(level_path)))
		{
			return success();
		}

		RH_TRY_QUIET(const World::Guid crate, registry.import_mesh("rock/pjtsT_tier_0.gltf"));

		World::Scene scene{ "Warehouse" };
		const World::Entity warehouse{ scene.create("Warehouse") };
		const World::Entity shelf{ scene.create("Shelf", warehouse, { .position = { -2.0f, 0.0f, 0.0f } }) };
		const World::Entity crate1_entity{ scene.create("Crate", shelf, { .position = { 0.0f, 0.5f, 0.0f } }) };

		scene.set_mesh(crate1_entity, crate);

		if (const Status cycle{ scene.set_parent(shelf, crate1_entity) }; !cycle)
		{
			RH_LOG_INFO(Category::Core, "example: cycle rejected: {:s}", cycle.error());
		}

		return World::save_level_source(scene, registry.source_path(level_path), registry);
	}

	[[nodiscard]] std::unique_ptr<World::Scene> load_startup_level(const World::Project& project, Assets::AssetSystem& assets)
	{
		const std::string& path{ project.settings().startup_level };
		if (path.empty())
		{
			RH_LOG_INFO(Category::Core, "project has no startup_level");
			return nullptr;
		}

		auto scene{ World::load_level(assets, { .path = path }) };
		if (!scene)
		{
			RH_LOG_ERROR(Category::Core, "cannot load startup level '{}': {}", path, scene.error());
			return nullptr;
		}

		RH_LOG_INFO(Category::Core, "level '{}': {} entities, {} roots", (*scene)->level_name(), (*scene)->entity_count(), (*scene)->roots().size());
		return std::move(*scene);
	}

	[[nodiscard]] std::string first_mesh_path(const World::Scene* scene)
	{
		std::string path{};
		if (!scene)
		{
			return path;
		}

		scene->traverse([&](World::Entity entity, u32) {
			if (!path.empty())
			{
				return;
			}

			if (const auto* mesh{ scene->registry().try_get<World::MeshComponent>(entity) })
			{
				if (const auto request{ scene->mesh_request(mesh->mesh) })
				{
					path = request->path;
				}
			}
		});

		return path;
	}

	[[nodiscard]] Status run(Config::EngineConfig& engineConfig, const World::Project& project)
	{
		RH_TRY(Category::Core, auto assets, create_asset_system(project));

		RH_LOG_IF_ERROR(Category::Core, create_example_level(project));
		const std::unique_ptr<World::Scene> level{ load_startup_level(project, *assets) };

		Config::DisplaySettings& display{ engineConfig.display };

		std::optional<DirectX::XMINT2> position{};
		if (display.x && display.y)
		{
			position = DirectX::XMINT2{ *display.x, *display.y };
		}

		RH_TRY(Category::Core, auto window, Window::create(
			{
				.width = display.width,
				.height = display.height,
				.position = position,
				.maximized = display.maximized,
				.resizable = display.resizable,
			}
		));

		struct PlacementSaver
		{
			const Window&            window;
			Config::DisplaySettings& display;

			~PlacementSaver()
			{
				const WindowPlacement placement{ window.placement() };

				if (placement.extent.x > 0 && placement.extent.y > 0)
				{
					display.width = placement.extent.x;
					display.height = placement.extent.y;
				}

				if (placement.position)
				{
					display.x = placement.position->x;
					display.y = placement.position->y;
				}

				display.maximized = placement.maximized;
			}
		} placement_saver{ *window, display };

		window->set_key_callback([&window](i32 key, i32, i32 action, i32)
			{
				if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS)
				{
					window->request_close();
				}
			}
		);

		Renderer::SceneRendererDesc rendererDesc{
			.settings = engineConfig.renderer,
			.window = window.get(),
			.vsync = engineConfig.display.vsync,
			.scene_file = first_mesh_path(level.get()),
			.assets = assets.get(),
		};

		RH_TRY(Category::Core, auto renderer, Renderer::Renderer::create(rendererDesc));

		Editor::EditorDesc editorDesc{
			.window = window.get(),
			.renderer = renderer.get(),
		};

		RH_TRY(Category::Core, auto editor, Editor::Editor::create(editorDesc));

		editor->setup([](Editor::Editor& ui)
			{
				ui.add_window<Editor::StatsWindow>();
			}
		);

		RH_CHECK(Category::Core, window->loop([&editor, &renderer]() -> Status
				{
					editor->update();
					return renderer->render();
				}
			)
		);

		return success();
	}
}

int main(int argc, char** argv)
{
	using namespace Rhapsody;

	auto options{ parse_arguments(argc, argv) };
	if (!options)
	{
		fmt::print(stderr, "{}\n\n{}", options.error(), USAGE);
		return 1;
	}

	if (options->help)
	{
		fmt::print("{}", USAGE);
		return 0;
	}

	const auto   log_path{ log_file() };
	Log::Options log_options{};
	if (log_path)
	{
		log_options.log_file = *log_path;
	}

	if (auto status{ Log::init(log_options) }; !status)
	{
		fmt::print(stderr, "{}\n", status.error());
		return 1;
	}

	if (log_path)
	{
		RH_LOG_INFO(Log::Category::Core, "logs in '{}'", std::filesystem::path{ log_options.log_file }.parent_path().string());
	}
	else
	{
		RH_LOG_WARN(Log::Category::Core, "no per-user log folder, logging to '{}': {}", log_options.log_file, log_path.error());
	}

#if defined(RHAPSODY_USE_MIMALLOC)
	RH_LOG_INFO(Log::Category::Core, "allocator: mimalloc {} (operator new/delete)", mi_version());
#else
	RH_LOG_INFO(Log::Category::Core, "allocator: CRT heap");
#endif

	auto project{ open_project(*options) };
	if (!project)
	{
		RH_LOG_ERROR(Log::Category::Core, "cannot open project: {}", project.error());
		Log::shutdown();
		return 1;
	}

	if (options->create_only)
	{
		Log::shutdown();
		return 0;
	}

	const std::filesystem::path config_path{ config_file() };

	auto loaded{ Config::load(config_path) };
	Config::EngineConfig engine_config{};

	if (loaded)
	{
		engine_config = std::move(*loaded);
	}
	else
	{
		RH_LOG_ERROR(Log::Category::Core, "Failed to load config, using defaults: {}", loaded.error());
	}

	const Status status{ run(engine_config, *project) };

	if (status)
	{
		RH_LOG_INFO(Log::Category::Core, "Shutdown completed successfully.");
	}

	if (loaded)
	{
		RH_LOG_IF_ERROR(Log::Category::Core, Config::save(engine_config, config_path));
	}

	Log::shutdown();
	return status ? 0 : 1;
}
