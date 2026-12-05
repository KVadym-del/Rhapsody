#include <AssetCooker.hpp>
#include <AssetSystem.hpp>
#include <Blob.hpp>
#include <FileIO.hpp>
#include <LevelFormat.hpp>
#include <PackFile.hpp>
#include <Project.hpp>

#include <Expected.hpp>
#include <Log.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if defined(RHAPSODY_USE_MIMALLOC)
#include <mimalloc-new-delete.h>
#endif

namespace
{
	using namespace Rhapsody;
	using namespace Rhapsody::Assets;
	using Log::Category;

	struct Options
	{
		std::filesystem::path              output{};
		std::filesystem::path              asset_root{ RHAPSODY_DEFAULT_ASSET_ROOT };
		std::filesystem::path              shader_root{ RHAPSODY_DEFAULT_SHADER_ROOT };
		std::vector<std::filesystem::path> include_dirs{ RHAPSODY_NRI_SHADER_INCLUDE_DIR };
		std::filesystem::path              cache{ "Cache" };
		std::filesystem::path              log{};
		std::vector<ShaderTarget>          targets{ ShaderTarget::DXBC, ShaderTarget::DXIL, ShaderTarget::SPIRV };
		AssetCooker::CookQuality           quality{ AssetCooker::CookQuality::High };
		i32                                level{ COMPRESSION_LEVEL_SHIP };
		bool                               keep_debug{};
		std::vector<std::string>           inputs{};
	};

	[[nodiscard]] std::string lower(std::string_view text)
	{
		std::string result{ text };
		for (char& c : result)
		{
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		return result;
	}

	[[nodiscard]] std::optional<TextureUsage> parse_usage(std::string_view text)
	{
		for (u32 i{}; i <= static_cast<u32>(TextureUsage::Uncompressed); ++i)
		{
			if (to_string(static_cast<TextureUsage>(i)) == text)
			{
				return static_cast<TextureUsage>(i);
			}
		}
		return std::nullopt;
	}

	[[nodiscard]] Result<Options> parse_arguments(int argc, char** argv)
	{
		Options options{};
		bool    explicit_cache{};

		const auto next{ [&](int& i, std::string_view flag) -> Result<std::string_view> {
			if (i + 1 >= argc)
			{
				return make_error_fmt(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "{} needs a value", flag);
			}
			return std::string_view{ argv[++i] };
		} };

		for (int i{ 1 }; i < argc; ++i)
		{
			const std::string_view argument{ argv[i] };

			if (argument == "--project")
			{
				RH_TRY_QUIET(const auto v, next(i, argument));
				RH_TRY_QUIET(const World::Project project, World::Project::load(std::filesystem::path{ v }));
				options.asset_root = project.asset_root();
				options.shader_root = project.shader_root();
				options.cache = project.cache_directory();
			}
			else if (argument == "--out")         { RH_TRY_QUIET(const auto v, next(i, argument)); options.output = v; }
			else if (argument == "--asset-root")  { RH_TRY_QUIET(const auto v, next(i, argument)); options.asset_root = v; }
			else if (argument == "--shader-root") { RH_TRY_QUIET(const auto v, next(i, argument)); options.shader_root = v; }
			else if (argument == "--include")     { RH_TRY_QUIET(const auto v, next(i, argument)); options.include_dirs.emplace_back(v); }
			else if (argument == "--cache")       { RH_TRY_QUIET(const auto v, next(i, argument)); options.cache = v; explicit_cache = true; }
			else if (argument == "--log")         { RH_TRY_QUIET(const auto v, next(i, argument)); options.log = v; }
			else if (argument == "--keep-debug")  { options.keep_debug = true; }
			else if (argument == "--quality")
			{
				RH_TRY_QUIET(const auto v, next(i, argument));
				if (v != "fast" && v != "high")
				{
					return make_error_fmt(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "--quality must be fast or high, got '{}'", v);
				}
				options.quality = v == "fast" ? AssetCooker::CookQuality::Fast : AssetCooker::CookQuality::High;
			}
			else if (argument == "--level")
			{
				RH_TRY_QUIET(const auto v, next(i, argument));
				options.level = std::atoi(std::string{ v }.c_str());
			}
			else if (argument == "--targets")
			{
				RH_TRY_QUIET(const auto v, next(i, argument));
				options.targets.clear();
				for (const std::string_view name : { "dxbc", "dxil", "spirv" })
				{
					if (lower(v).find(name) != std::string::npos)
					{
						options.targets.push_back(name == "dxbc" ? ShaderTarget::DXBC : name == "dxil" ? ShaderTarget::DXIL : ShaderTarget::SPIRV);
					}
				}
			}
			else if (argument.starts_with("--"))
			{
				return make_error_fmt(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "unknown option '{}'", argument);
			}
			else
			{
				options.inputs.emplace_back(argument);
			}
		}

		if (options.output.empty())
		{
			return make_error(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "--out <pack> is required");
		}

		if (options.inputs.empty() && options.log.empty())
		{
			return make_error(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "nothing to cook: pass inputs and/or --log");
		}

		if (!explicit_cache && options.quality == AssetCooker::CookQuality::High)
		{
			options.cache /= "Shipping";
		}

		return options;
	}

	class Cook
	{
	public:
		Cook(AssetSystem& assets, PackWriter& pack, const Options& options)
			: m_assets{ assets }
			, m_pack{ pack }
			, m_options{ options }
		{}

		void request(const AnyRequest& request)
		{
			if (const auto* shader{ std::get_if<ShaderRequest>(&request) })
			{
				ShaderRequest shipping{ *shader };
				if (!m_options.keep_debug)
				{
					shipping.debug_info = false;
					shipping.optimize = true;
				}

				for (const ShaderTarget target : m_options.targets)
				{
					shipping.target = target;
					add(shipping, m_assets.load_shader_blob(shipping));
				}
				return;
			}

			if (const auto* texture{ std::get_if<TextureRequest>(&request) })
			{
				add(*texture, m_assets.load_texture_blob(*texture));
				return;
			}

			if (const auto* level{ std::get_if<LevelRequest>(&request) })
			{
				auto blob{ m_assets.load_level_blob(*level) };

				if (blob)
				{
					if (auto decoded{ decode_blob(blob->blob, AssetType::Level, LEVEL_FORMAT_VERSION) })
					{
						if (auto document{ World::decode_level_beve(decoded->payload) })
						{
							for (const World::LevelAssetEntry& asset : document->assets)
							{
								if (asset.kind == World::AssetKind::Mesh)
								{
									this->request(World::make_mesh_request(asset.guid, asset.path, asset.mesh.value_or(World::MeshImportSettings{})));
								}
								else
								{
									this->request(World::make_texture_request(asset.guid, asset.path, asset.texture.value_or(World::TextureImportSettings{})));
								}
							}
						}
					}
				}

				add(*level, std::move(blob));
				return;
			}

			const auto& mesh{ std::get<MeshRequest>(request) };
			auto        blob{ m_assets.load_mesh_blob(mesh) };

			if (blob)
			{
				if (auto decoded{ decode_blob(blob->blob, AssetType::Mesh, MESH_FORMAT_VERSION) })
				{
					if (auto data{ read_mesh_payload(decoded->payload) })
					{
						for (const MeshMaterial& material : data->materials)
						{
							for (u32 slot{}; slot < TEXTURE_SLOT_COUNT; ++slot)
							{
								TextureRequest texture{ data->texture_request(material, static_cast<TextureSlot>(slot)) };
								if (!texture.path.empty())
								{
									this->request(texture);
								}
							}
						}
					}
				}
			}

			add(mesh, std::move(blob));
		}

		[[nodiscard]] u32 failures() const noexcept { return m_failures; }
		[[nodiscard]] u32 added() const noexcept { return m_added; }

	private:
		void add(const AnyRequest& request, Result<LoadedBlob> blob)
		{
			const Hash128 id{ request_id(request) };
			if (!m_seen.insert(id).second)
			{
				return;
			}

			const std::string line{ to_record_line(request) };

			if (!blob)
			{
				RH_LOG_ERROR(Category::Assets, "FAILED {}: {}", line, blob.error());
				++m_failures;
				return;
			}

			auto shipped{ recompress_blob(blob->blob, Codec::Zstd, m_options.level) };
			if (!shipped)
			{
				RH_LOG_ERROR(Category::Assets, "FAILED {}: {}", line, shipped.error());
				++m_failures;
				return;
			}

			if (auto status{ m_pack.add(*shipped) }; !status)
			{
				RH_LOG_ERROR(Category::Assets, "FAILED {}: {}", line, status.error());
				++m_failures;
				return;
			}

			m_bytes += shipped->size();
			++m_added;
			RH_LOG_INFO(Category::Assets, "packed {} ({} bytes)", line, shipped->size());
		}

		AssetSystem&       m_assets;
		PackWriter&        m_pack;
		const Options&     m_options;
		std::set<Hash128>  m_seen{};
		u32                m_failures{};
		u32                m_added{};
		u64                m_bytes{};
	};

	[[nodiscard]] Result<AnyRequest> input_request(std::string_view input)
	{
		std::string path{ input };
		std::optional<TextureUsage> usage{};

		if (const usize at{ path.rfind('@') }; at != std::string::npos)
		{
			usage = parse_usage(path.substr(at + 1));
			if (!usage)
			{
				return make_error_fmt(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "unknown texture usage in '{}'", input);
			}
			path.resize(at);
		}

		const std::string extension{ lower(std::filesystem::path{ path }.extension().string()) };

		if (extension == ".hlsl")
		{
			return ShaderRequest{ .path = path };
		}

		if (extension == ".gltf" || extension == ".glb" || extension == ".fbx" || extension == ".obj")
		{
			return MeshRequest{ .path = path };
		}

		if (extension == ".rhlevel")
		{
			return LevelRequest{ .path = path };
		}

		return TextureRequest{ .path = path, .usage = usage.value_or(TextureUsage::ColorSRGB) };
	}

	[[nodiscard]] Status list_pack(const std::filesystem::path& path)
	{
		RH_TRY(Category::Assets, auto pack, PackReader::open(path));

		u32 broken{};
		for (const PackEntry& entry : pack->entries())
		{
			auto blob{ pack->read(entry.asset_id) };
			auto header{ blob ? read_blob_header(*blob) : Result<BlobHeader>{ std::unexpected(blob.error()) } };

			if (!header)
			{
				fmt::print("{}  BROKEN  {}\n", entry.asset_id.to_hex(), header.error());
				++broken;
				continue;
			}

			auto decoded{ decode_blob(*blob, header->type, header->type_version) };
			if (!decoded)
			{
				fmt::print("{}  BROKEN  {}\n", entry.asset_id.to_hex(), decoded.error());
				++broken;
				continue;
			}

			const f64   ratio{ header->payload_size ? 100.0 * static_cast<f64>(header->stored_size) / static_cast<f64>(header->payload_size) : 0.0 };
			std::string details{};

			switch (header->type)
			{
				case AssetType::Shader:
					if (auto shader{ read_shader_payload(decoded->payload) })
					{
						details = fmt::format("shader  {} {} '{}', {} bytes of bytecode", to_string(shader->target), to_string(shader->stage), shader->entry_point, shader->bytecode.size());
					}
					break;
				case AssetType::Texture:
					if (auto texture{ read_texture_payload(std::move(decoded->payload)) })
					{
						const TextureHeader& t{ texture->header };
						details = fmt::format("texture {}x{}x{}, {} mips, {} layers, DXGI format {}{}", t.width, t.height, t.depth, t.mip_count, t.array_size, t.dxgi_format, has_flag(t.flags, TextureFlags::SRGB) ? " (sRGB)" : "");
					}
					break;
				case AssetType::Mesh:
					if (auto mesh{ read_mesh_payload(decoded->payload) })
					{
						std::string lods{};
						for (const MeshSubmesh& submesh : mesh->submeshes)
						{
							lods += fmt::format("{}[", lods.empty() ? "" : " ");
							for (u32 lod{}; lod < submesh.lod_count; ++lod)
							{
								lods += fmt::format("{}{}", lod ? "," : "", submesh.lods[lod].index_count / 3);
							}
							lods += "]";
						}

						const MeshHeader& m{ mesh->header };
						details = fmt::format(
							"mesh    {} vertices, {}-bit indices, {} materials, {} submeshes, triangles per LOD {}, radius {:.3f}{}",
							m.vertex_count, mesh->index32() ? 32 : 16, m.material_count, m.submesh_count, lods, m.bounding_sphere.w,
							has_flag(m.flags, MeshFlags::VertexColors) ? ", vertex colors" : "");

						for (const MeshMaterial& material : mesh->materials)
						{
							for (u32 slot{}; slot < TEXTURE_SLOT_COUNT; ++slot)
							{
								if (const auto texture{ mesh->string(material.textures[slot]) }; !texture.empty())
								{
									details += fmt::format("\n{:34}  slot {} -> {}", "", slot, texture);
								}
							}
						}
					}
					break;
				case AssetType::Level:
					if (auto level{ World::decode_level_beve(decoded->payload) })
					{
						details = fmt::format("level   '{}', {} entities, {} referenced assets", level->name, level->entities.size(), level->assets.size());
					}
					break;
				default:
					break;
			}

			if (details.empty())
			{
				fmt::print("{}  BROKEN  payload does not parse\n", entry.asset_id.to_hex());
				++broken;
				continue;
			}

			fmt::print("{}  {:>8} B ({:5.1f}%)  {}\n", entry.asset_id.to_hex(), entry.size, ratio, details);
		}

		fmt::print("{} entries, {} broken\n", pack->entries().size(), broken);
		return broken == 0 ? success() : make_error_fmt(ErrorCode::CORRUPTED_FILE, "{} broken entries", broken);
	}

	[[nodiscard]] Status run(const Options& options)
	{
		RH_TRY(Category::Assets, auto cooker, AssetCooker::create_asset_cooker({
			.asset_root = options.asset_root,
			.shader_root = options.shader_root,
			.shader_include_dirs = options.include_dirs,
			.quality = options.quality,
		}));

		RH_TRY(Category::Assets, auto assets, AssetSystem::create({ .cache_directory = options.cache, .cooker = cooker }));
		RH_TRY(Category::Assets, auto pack, PackWriter::create(options.output));

		Cook cook{ *assets, *pack, options };
		const auto start{ std::chrono::steady_clock::now() };

		if (!options.log.empty())
		{
			std::ifstream log{ options.log };
			if (!log)
			{
				return make_error_fmt(ErrorCode::FILE_NOT_FOUND, "cannot open request log '{}'", options.log.string());
			}

			u32 line_number{};
			for (std::string line{}; std::getline(log, line);)
			{
				++line_number;
				if (line.empty())
				{
					continue;
				}

				if (const auto request{ parse_record_line(line) })
				{
					cook.request(*request);
				}
				else
				{
					RH_LOG_WARN(Category::Assets, "{}:{}: unrecognised request line", options.log.string(), line_number);
				}
			}
		}

		for (const std::string& input : options.inputs)
		{
			RH_TRY(Category::Assets, const AnyRequest request, input_request(input));
			cook.request(request);
		}

		RH_CHECK(Category::Assets, pack->finish());

		const auto elapsed{ std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count() };
		std::error_code error{};
		const auto size{ std::filesystem::file_size(options.output, error) };

		RH_LOG_INFO(Category::Assets, "wrote '{}': {} assets, {} bytes, {} failure(s), {:.2f} s", options.output.string(), cook.added(), size, cook.failures(), elapsed);

		if (cook.failures() != 0)
		{
			return make_error_fmt(ErrorCode::PACK_WRITE_FAILED, "{} asset(s) failed to cook", cook.failures());
		}

		return success();
	}
}

int main(int argc, char** argv)
{
	if (auto status{ Log::init() }; !status)
	{
		fmt::print(stderr, "{}\n", status.error());
		return 1;
	}

#if defined(RHAPSODY_USE_MIMALLOC)
	RH_LOG_INFO(Category::Assets, "allocator: mimalloc {} (operator new/delete)", mi_version());
#else
	RH_LOG_INFO(Category::Assets, "allocator: CRT heap");
#endif

	int exit_code{ 0 };

	if (argc == 3 && std::string_view{ argv[1] } == "--list")
	{
		exit_code = list_pack(argv[2]) ? 0 : 1;
	}
	else if (auto options{ parse_arguments(argc, argv) }; !options)
	{
		fmt::print(stderr, "{}\n\nusage: Rhapsody_Cook --out <pack> [--log <requests>] [--targets dxbc,dxil,spirv] [--quality fast|high] [--level N]\n"
			"                        [--asset-root DIR] [--shader-root DIR] [--include DIR] [--cache DIR] [--keep-debug] [inputs...]\n",
			options.error().message());
		exit_code = 2;
	}
	else if (auto status{ run(*options) }; !status)
	{
		RH_LOG_ERROR(Category::Assets, "{}", status.error());
		exit_code = 1;
	}

	Log::shutdown();
	return exit_code;
}
