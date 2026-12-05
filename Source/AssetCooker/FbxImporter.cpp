#include "Importers.hpp"

#include <FileIO.hpp>
#include <Log.hpp>

#include <ufbx.h>

#include <DirectXMath.h>

#include <memory>
#include <unordered_map>

namespace Rhapsody::AssetCooker
{
	using namespace Assets;
	using namespace DirectX;

	namespace
	{
		using Log::Category;

		struct SceneDeleter
		{
			void operator()(ufbx_scene* scene) const noexcept { ufbx_free_scene(scene); }
		};

		using SceneHandle = std::unique_ptr<ufbx_scene, SceneDeleter>;

		[[nodiscard]] std::string_view view(const ufbx_string& text) noexcept
		{
			return { text.data, text.length };
		}

		[[nodiscard]] std::filesystem::path to_path(const ufbx_string& text)
		{
			return std::filesystem::path{ std::u8string{ reinterpret_cast<const char8_t*>(text.data), text.length } };
		}

		[[nodiscard]] Result<SceneHandle> load_scene(const std::filesystem::path& path)
		{
			ufbx_load_opts options{};
			options.target_axes = ufbx_axes_right_handed_y_up;
			options.target_unit_meters = 1.0f;
			options.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
			options.generate_missing_normals = true;
			options.load_external_files = true;          // .mtl for .obj
			options.ignore_missing_external_files = true;

			const std::u8string utf8{ path.u8string() };

			ufbx_error  error{};
			SceneHandle scene{ ufbx_load_file(reinterpret_cast<const char*>(utf8.c_str()), &options, &error) };

			if (!scene)
			{
				char message[512]{};
				ufbx_format_error(message, sizeof(message), &error);
				return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "ufbx: cannot load '{}': {}", path.string(), message);
			}

			return scene;
		}

		[[nodiscard]] XMMATRIX to_xm(const ufbx_matrix& m) noexcept
		{
			return XMMATRIX{
				static_cast<f32>(m.m00), static_cast<f32>(m.m10), static_cast<f32>(m.m20), 0.0f,
				static_cast<f32>(m.m01), static_cast<f32>(m.m11), static_cast<f32>(m.m21), 0.0f,
				static_cast<f32>(m.m02), static_cast<f32>(m.m12), static_cast<f32>(m.m22), 0.0f,
				static_cast<f32>(m.m03), static_cast<f32>(m.m13), static_cast<f32>(m.m23), 1.0f,
			};
		}

		[[nodiscard]] XMVECTOR to_xm(const ufbx_vec3& v, f32 w = 0.0f) noexcept
		{
			return XMVectorSet(static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z), w);
		}

		[[nodiscard]] XMVECTOR to_xm(const ufbx_vec4& v) noexcept
		{
			return XMVectorSet(static_cast<f32>(v.x), static_cast<f32>(v.y), static_cast<f32>(v.z), static_cast<f32>(v.w));
		}

		[[nodiscard]] const ufbx_texture* file_texture(const ufbx_texture* texture) noexcept
		{
			if (!texture)
			{
				return nullptr;
			}

			if (texture->type != UFBX_TEXTURE_FILE && texture->file_textures.count > 0)
			{
				return texture->file_textures.data[0];
			}

			return texture;
		}

		[[nodiscard]] std::string texture_asset_path(const ufbx_texture* texture, const std::filesystem::path& fbx_path, const ImportContext& context)
		{
			texture = file_texture(texture);
			if (!texture)
			{
				return {};
			}

			if (texture->content.size > 0)
			{
				return fmt::format("{}#{}", to_asset_path(fbx_path, context.asset_root), texture->typed_id);
			}

			const std::filesystem::path directory{ fbx_path.parent_path() };
			const std::filesystem::path candidates[]{
				directory / to_path(texture->relative_filename),
				to_path(texture->filename),
				to_path(texture->absolute_filename),
				directory / to_path(texture->filename).filename(),
			};

			for (const std::filesystem::path& candidate : candidates)
			{
				std::error_code error{};
				if (!candidate.empty() && candidate.has_filename() && std::filesystem::is_regular_file(candidate, error))
				{
					return to_asset_path(candidate, context.asset_root);
				}
			}

			RH_LOG_WARN(Category::Assets, "'{}': texture '{}' not found", fbx_path.string(), view(texture->filename));
			return {};
		}

		[[nodiscard]] ImportedMaterial convert_material(const ufbx_material& material, const std::filesystem::path& fbx_path, const ImportContext& context)
		{
			ImportedMaterial result{ .name = std::string{ view(material.name) } };
			MeshMaterial&    factors{ result.factors };

			const ufbx_material_pbr_maps& pbr{ material.pbr };

			const f32 base_factor{ pbr.base_factor.has_value ? static_cast<f32>(pbr.base_factor.value_real) : 1.0f };
			if (pbr.base_color.has_value)
			{
				const XMVECTOR color{ XMVectorScale(to_xm(pbr.base_color.value_vec4), base_factor) };
				XMStoreFloat4(&factors.base_color_factor, XMVectorSetW(color, factors.base_color_factor.w));
			}

			if (pbr.opacity.has_value && pbr.opacity.value_real < 1.0)
			{
				factors.base_color_factor.w = static_cast<f32>(pbr.opacity.value_real);
				factors.alpha_mode = AlphaMode::Blend;
			}

			factors.metallic_factor = pbr.metalness.has_value ? static_cast<f32>(pbr.metalness.value_real) : 0.0f;
			factors.roughness_factor = pbr.roughness.has_value ? static_cast<f32>(pbr.roughness.value_real) : 0.5f;

			if (pbr.emission_color.has_value)
			{
				const f32 strength{ pbr.emission_factor.has_value ? static_cast<f32>(pbr.emission_factor.value_real) : 1.0f };
				XMStoreFloat3(&factors.emissive_factor, XMVectorScale(to_xm(pbr.emission_color.value_vec3), strength));
			}

			const auto assign{ [&](TextureSlot slot, const ufbx_texture* texture) {
				if (texture)
				{
					result.textures[static_cast<u32>(slot)] = texture_asset_path(texture, fbx_path, context);
				}
			} };

			assign(TextureSlot::BaseColor, pbr.base_color.texture ? pbr.base_color.texture : material.fbx.diffuse_color.texture);
			assign(TextureSlot::Normal, pbr.normal_map.texture ? pbr.normal_map.texture : material.fbx.normal_map.texture);
			assign(TextureSlot::Emissive, pbr.emission_color.texture);
			assign(TextureSlot::Occlusion, pbr.ambient_occlusion.texture);

			if (pbr.roughness.texture || pbr.metalness.texture)
			{
				RH_LOG_DEBUG(Category::Assets, "'{}': material '{}' has separate roughness/metalness maps; using factors only", fbx_path.string(), result.name);
			}

			return result;
		}
	}

	Result<ImportedScene> import_ufbx(const std::filesystem::path& path, const ImportContext& context)
	{
		RH_TRY_QUIET(const SceneHandle scene, load_scene(path));

		ImportedScene result{};
		result.dependencies.push_back(path);

		if (std::filesystem::path mtl{ path }; path.extension() == ".obj" && std::filesystem::exists(mtl.replace_extension(".mtl")))
		{
			result.dependencies.push_back(mtl);
		}

		std::unordered_map<const ufbx_material*, u32> material_indices{};

		const auto material_index{ [&](const ufbx_material* material) -> u32 {
			if (const auto it{ material_indices.find(material) }; it != material_indices.end())
			{
				return it->second;
			}

			const u32 index{ static_cast<u32>(result.materials.size()) };
			result.materials.push_back(material ? convert_material(*material, path, context) : ImportedMaterial{ .name = "default" });
			material_indices.emplace(material, index);
			return index;
		} };

		std::vector<u32> triangle(64 * 3);

		for (usize n{}; n < scene->nodes.count; ++n)
		{
			const ufbx_node& node{ *scene->nodes.data[n] };
			if (!node.mesh)
			{
				continue;
			}

			const ufbx_mesh& mesh{ *node.mesh };
			triangle.resize(std::max<usize>(triangle.size(), mesh.max_face_triangles * 3));

			const XMMATRIX world{ to_xm(node.geometry_to_world) };
			const XMMATRIX normal_matrix{ XMMatrixTranspose(XMMatrixInverse(nullptr, world)) };
			const bool     mirrored{ XMVectorGetX(XMMatrixDeterminant(world)) < 0.0f };

			const bool has_tangents{ mesh.vertex_tangent.exists && mesh.vertex_bitangent.exists && mesh.vertex_normal.exists };

			for (usize p{}; p < mesh.material_parts.count; ++p)
			{
				const ufbx_mesh_part& part{ mesh.material_parts.data[p] };
				if (part.num_triangles == 0)
				{
					continue;
				}

				const ufbx_material* material{
					part.index < node.materials.count ? node.materials.data[part.index]
					: part.index < mesh.materials.count ? mesh.materials.data[part.index] : nullptr
				};

				ImportedPrimitive out{ .material = material_index(material) };
				out.positions.reserve(part.num_triangles * 3);

				for (usize f{}; f < part.face_indices.count; ++f)
				{
					const ufbx_face face{ mesh.faces.data[part.face_indices.data[f]] };
					const u32       triangles{ ufbx_triangulate_face(triangle.data(), triangle.size(), &mesh, face) };

					for (u32 corner{}; corner < triangles * 3; ++corner)
					{
						const u32 index{ triangle[corner] };

						XMFLOAT3 position{};
						XMStoreFloat3(&position, XMVector3TransformCoord(to_xm(ufbx_get_vertex_vec3(&mesh.vertex_position, index)), world));
						out.positions.push_back(position);

						XMVECTOR normal{ g_XMZero };
						if (mesh.vertex_normal.exists)
						{
							normal = XMVector3Normalize(XMVector3TransformNormal(to_xm(ufbx_get_vertex_vec3(&mesh.vertex_normal, index)), normal_matrix));
							XMFLOAT3 stored{};
							XMStoreFloat3(&stored, normal);
							out.normals.push_back(stored);
						}

						if (mesh.vertex_uv.exists)
						{
							const ufbx_vec2 uv{ ufbx_get_vertex_vec2(&mesh.vertex_uv, index) };
							out.uvs.push_back({ static_cast<f32>(uv.x), 1.0f - static_cast<f32>(uv.y) }); // FBX: origin bottom-left
						}

						if (has_tangents)
						{
							const XMVECTOR tangent{ XMVector3Normalize(XMVector3TransformNormal(to_xm(ufbx_get_vertex_vec3(&mesh.vertex_tangent, index)), world)) };
							const XMVECTOR bitangent{ XMVector3TransformNormal(to_xm(ufbx_get_vertex_vec3(&mesh.vertex_bitangent, index)), world) };
							const f32 sign{ XMVectorGetX(XMVector3Dot(XMVector3Cross(normal, tangent), bitangent)) < 0.0f ? -1.0f : 1.0f };

							XMFLOAT4 stored{};
							XMStoreFloat4(&stored, XMVectorSetW(tangent, sign));
							out.tangents.push_back(stored);
						}

						if (mesh.vertex_color.exists)
						{
							const ufbx_vec4 color{ ufbx_get_vertex_vec4(&mesh.vertex_color, index) };
							out.colors.push_back({ static_cast<f32>(color.x), static_cast<f32>(color.y), static_cast<f32>(color.z), static_cast<f32>(color.w) });
						}
					}
				}

				out.indices.resize(out.positions.size());
				for (u32 i{}; i < out.indices.size(); ++i)
				{
					out.indices[i] = i;
				}

				if (mirrored)
				{
					for (usize i{}; i + 2 < out.indices.size(); i += 3)
					{
						std::swap(out.indices[i + 1], out.indices[i + 2]);
					}
				}

				result.primitives.push_back(std::move(out));
			}
		}

		if (result.primitives.empty())
		{
			return make_error_fmt(ErrorCode::MESH_IMPORT_FAILED, "'{}' contains no polygon geometry", path.string());
		}

		return result;
	}

	Result<EmbeddedImage> load_ufbx_texture(const std::filesystem::path& container, u32 texture_index)
	{
		RH_TRY_QUIET(const SceneHandle scene, load_scene(container));

		if (texture_index >= scene->textures.count)
		{
			return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "'{}' has no texture {}", container.string(), texture_index);
		}

		const ufbx_texture& texture{ *scene->textures.data[texture_index] };
		if (texture.content.size == 0)
		{
			return make_error_fmt(ErrorCode::TEXTURE_COOK_FAILED, "'{}': texture {} is not embedded", container.string(), texture_index);
		}

		const auto* bytes{ static_cast<const std::byte*>(texture.content.data) };

		return EmbeddedImage{
			.bytes = { bytes, bytes + texture.content.size },
			.extension_hint = to_path(texture.filename).extension().string(),
			.dependencies = { container },
		};
	}
}
