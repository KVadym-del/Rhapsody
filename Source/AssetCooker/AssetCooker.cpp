#include "AssetCooker.hpp"
#include "Importers.hpp"
#include "MeshCooker.hpp"
#include "ShaderCompiler.hpp"
#include "TextureCooker.hpp"

#include <FileIO.hpp>
#include <LevelFormat.hpp>
#include <Log.hpp>

#include <algorithm>
#include <cctype>

namespace Rhapsody::AssetCooker
{
	using namespace Assets;

	namespace
	{
		using Log::Category;

		constexpr u32 SHADER_COOKER_VERSION{ 1 };
		constexpr u32 TEXTURE_COOKER_VERSION{ 1 };
		constexpr u32 MESH_COOKER_VERSION{ 2 };
		constexpr u32 LEVEL_COOKER_VERSION{ 1 };

		[[nodiscard]] std::filesystem::path resolve(const std::filesystem::path& root, std::string_view relative)
		{
			const std::string normalized{ normalize_asset_path(relative).string() };
			return root / std::filesystem::path{ std::u8string{ normalized.begin(), normalized.end() } };
		}

		class AssetCookerImpl final : public IAssetCooker
		{
		public:
			AssetCookerImpl(AssetCookerDesc desc, std::unique_ptr<ShaderCompiler> shader_compiler)
				: m_desc{ std::move(desc) }
				, m_shader_compiler{ std::move(shader_compiler) }
			{
				m_include_dirs.push_back(m_desc.shader_root);
				m_include_dirs.insert(m_include_dirs.end(), m_desc.shader_include_dirs.begin(), m_desc.shader_include_dirs.end());
			}

			[[nodiscard]] Hash128 cook_key(AssetType type) const override
			{
				Hasher hasher{};
				hasher.add(type);

				switch (type)
				{
					case AssetType::Shader:
						hasher.add(SHADER_COOKER_VERSION).add_hash(m_shader_compiler->version_hash());
						break;
					case AssetType::Texture:
						hasher.add(TEXTURE_COOKER_VERSION).add(m_desc.quality);
						break;
					case AssetType::Mesh:
						hasher.add(MESH_COOKER_VERSION).add(MeshCookSettings{}.lod_target_error).add(MeshCookSettings{}.meshopt_encode);
						break;
					case AssetType::Level:
						hasher.add(LEVEL_COOKER_VERSION).add(World::LEVEL_DOCUMENT_VERSION);
						break;
					default:
						break;
				}

				return hasher.finish();
			}

			[[nodiscard]] Result<CookResult> cook_shader(const ShaderRequest& request) override
			{
				const std::filesystem::path source{ resolve(m_desc.shader_root, request.path) };

				auto compiled{ m_shader_compiler->compile(request, source, m_include_dirs) };
				if (!compiled)
				{
					return std::unexpected(std::move(compiled).error());
				}

				if (!compiled->warnings.empty())
				{
					RH_LOG_WARN(Category::Assets, "{} ({}):\n{}", request.path, to_string(request.target), compiled->warnings);
				}

				return CookResult{
					.payload = write_shader_payload(request.resolved_stage(), request.target, request.entry_point, compiled->bytecode),
					.dependencies = std::move(compiled->dependencies),
				};
			}

			[[nodiscard]] Result<CookResult> cook_texture(const TextureRequest& request) override
			{
				return AssetCooker::cook_texture(request, m_desc.asset_root, { .high_quality = m_desc.quality == CookQuality::High });
			}

			[[nodiscard]] Result<CookResult> cook_mesh(const MeshRequest& request) override
			{
				const std::filesystem::path source{ resolve(m_desc.asset_root, request.path) };

				std::string extension{ source.extension().string() };
				std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

				const ImportContext context{ .asset_root = m_desc.asset_root };

				Result<ImportedScene> scene{
					extension == ".gltf" || extension == ".glb" ? import_gltf(source, context)
					: extension == ".fbx" || extension == ".obj" ? import_ufbx(source, context)
					: make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "'{}': unsupported mesh format '{}'", request.path, extension)
				};

				if (!scene)
				{
					return std::unexpected(std::move(scene).error());
				}

				std::vector<std::filesystem::path> dependencies{ std::move(scene->dependencies) };

				auto payload{ cook_mesh_payload(std::move(*scene), { .generate_lods = request.generate_lods }) };
				if (!payload)
				{
					return std::unexpected(std::move(payload).error());
				}

				return CookResult{ .payload = std::move(*payload), .dependencies = std::move(dependencies) };
			}

			[[nodiscard]] Result<CookResult> cook_level(const LevelRequest& request) override
			{
				return World::cook_level(request, m_desc.asset_root);
			}

		private:
			AssetCookerDesc                    m_desc{};
			std::unique_ptr<ShaderCompiler>    m_shader_compiler{};
			std::vector<std::filesystem::path> m_include_dirs{};
		};
	}

	Result<std::shared_ptr<IAssetCooker>> create_asset_cooker(const AssetCookerDesc& desc)
	{
		RH_TRY_QUIET(auto shader_compiler, ShaderCompiler::create());

		RH_LOG_INFO(
			Category::Assets,
			"asset cooker: assets '{}', shaders '{}', quality {}",
			desc.asset_root.string(),
			desc.shader_root.string(),
			desc.quality == CookQuality::High ? "high" : "fast"
		);

		return std::make_shared<AssetCookerImpl>(desc, std::move(shader_compiler));
	}
}
