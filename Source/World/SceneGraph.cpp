#include "SceneGraph.hpp"

#include <FileIO.hpp>
#include <Log.hpp>

#include <algorithm>

namespace Rhapsody::World
{
	using namespace DirectX;

	namespace
	{
		using Log::Category;

		const std::string EMPTY_STRING{};
	}

	XMMATRIX XM_CALLCONV TransformComponent::matrix() const noexcept
	{
		return XMMatrixAffineTransformation(XMLoadFloat3(&scale), g_XMZero, XMLoadFloat4(&rotation), XMLoadFloat3(&position));
	}

	XMFLOAT4 TransformComponent::rotation_from_degrees(f32 pitch, f32 yaw, f32 roll) noexcept
	{
		XMFLOAT4 q{};
		XMStoreFloat4(&q, XMQuaternionNormalize(XMQuaternionRotationRollPitchYaw(
			XMConvertToRadians(pitch), XMConvertToRadians(yaw), XMConvertToRadians(roll))));
		return q;
	}


	Scene::Scene(std::string name)
		: m_name{ std::move(name) }
	{}

	Entity Scene::create(std::string_view name, Entity parent, const TransformComponent& transform)
	{
		const Entity entity{ m_registry.create() };

		const Guid id{ Guid::generate() };
		m_ids.emplace(id, entity);

		m_registry.emplace<IdComponent>(entity, id);
		m_registry.emplace<NameComponent>(entity, std::string{ name });
		m_registry.emplace<TransformComponent>(entity, transform);
		m_registry.emplace<WorldTransformComponent>(entity);
		m_registry.emplace<HierarchyComponent>(entity);

		attach(entity, parent != NULL_ENTITY && valid(parent) ? parent : NULL_ENTITY);
		XMStoreFloat4x4(&m_registry.get<WorldTransformComponent>(entity).matrix, compute_world(entity));
		return entity;
	}

	void Scene::attach(Entity entity, Entity parent)
	{
		m_registry.get<HierarchyComponent>(entity).parent = parent;

		if (parent == NULL_ENTITY)
		{
			m_roots.push_back(entity);
		}
		else
		{
			m_registry.get<HierarchyComponent>(parent).children.push_back(entity);
		}
	}

	void Scene::detach(Entity entity)
	{
		HierarchyComponent& node{ m_registry.get<HierarchyComponent>(entity) };
		std::vector<Entity>& siblings{ node.parent == NULL_ENTITY ? m_roots : m_registry.get<HierarchyComponent>(node.parent).children };

		std::erase(siblings, entity);
		node.parent = NULL_ENTITY;
	}

	void Scene::destroy(Entity entity)
	{
		if (!valid(entity))
		{
			return;
		}

		const std::vector<Entity> children{ m_registry.get<HierarchyComponent>(entity).children };
		for (const Entity child : children)
		{
			destroy(child);
		}

		detach(entity);
		m_ids.erase(m_registry.get<IdComponent>(entity).id);
		m_registry.destroy(entity);
	}

	Status Scene::set_parent(Entity child, Entity parent, bool keep_world_transform)
	{
		if (!valid(child) || (parent != NULL_ENTITY && !valid(parent)))
		{
			return make_error(ErrorCode::SCENE_HIERARCHY_INVALID, "set_parent: invalid entity");
		}

		for (Entity ancestor{ parent }; ancestor != NULL_ENTITY; ancestor = this->parent(ancestor))
		{
			if (ancestor == child)
			{
				return make_error_fmt(ErrorCode::SCENE_HIERARCHY_INVALID, "cannot parent '{}' under its own descendant '{}'", name(child), name(parent));
			}
		}

		if (this->parent(child) == parent)
		{
			return success();
		}

		if (keep_world_transform)
		{
			const XMMATRIX parent_world{ parent == NULL_ENTITY ? XMMatrixIdentity() : compute_world(parent) };
			const XMMATRIX local{ XMMatrixMultiply(compute_world(child), XMMatrixInverse(nullptr, parent_world)) };

			XMVECTOR scale{}, rotation{}, translation{};
			if (!XMMatrixDecompose(&scale, &rotation, &translation, local))
			{
				return make_error_fmt(ErrorCode::SCENE_HIERARCHY_INVALID, "cannot keep the world transform of '{}' (degenerate / sheared matrix)", name(child));
			}

			TransformComponent& transform{ m_registry.get<TransformComponent>(child) };
			XMStoreFloat3(&transform.scale, scale);
			XMStoreFloat4(&transform.rotation, XMQuaternionNormalize(rotation));
			XMStoreFloat3(&transform.position, translation);
		}

		detach(child);
		attach(child, parent);
		return success();
	}

	void Scene::set_mesh(Entity entity, const Guid& mesh)
	{
		m_registry.emplace_or_replace<MeshComponent>(entity, mesh);
	}

	void Scene::clear_mesh(Entity entity)
	{
		m_registry.remove<MeshComponent>(entity);
	}

	void Scene::rename(Entity entity, std::string_view name)
	{
		m_registry.get<NameComponent>(entity).value = name;
	}


	Entity Scene::find(const Guid& id) const noexcept
	{
		const auto it{ m_ids.find(id) };
		return it != m_ids.end() ? it->second : NULL_ENTITY;
	}

	Entity Scene::find_path(std::string_view path) const
	{
		std::span<const Entity> level{ m_roots };
		Entity                  found{ NULL_ENTITY };

		while (!path.empty())
		{
			const usize            slash{ path.find('/') };
			const std::string_view segment{ path.substr(0, slash) };
			path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);

			const auto it{ std::ranges::find_if(level, [&](Entity e) { return name(e) == segment; }) };
			if (it == level.end())
			{
				return NULL_ENTITY;
			}

			found = *it;
			level = children(found);
		}

		return found;
	}

	Entity Scene::parent(Entity entity) const
	{
		return m_registry.get<HierarchyComponent>(entity).parent;
	}

	std::span<const Entity> Scene::children(Entity entity) const
	{
		return m_registry.get<HierarchyComponent>(entity).children;
	}

	const Guid& Scene::id(Entity entity) const
	{
		return m_registry.get<IdComponent>(entity).id;
	}

	const std::string& Scene::name(Entity entity) const
	{
		const auto* component{ m_registry.try_get<NameComponent>(entity) };
		return component ? component->value : EMPTY_STRING;
	}

	TransformComponent& Scene::transform(Entity entity)
	{
		return m_registry.get<TransformComponent>(entity);
	}

	const XMFLOAT4X4& Scene::world(Entity entity) const
	{
		return m_registry.get<WorldTransformComponent>(entity).matrix;
	}

	void Scene::traverse(const std::function<void(Entity, u32)>& visitor) const
	{
		const std::function<void(Entity, u32)> visit{ [&](Entity entity, u32 depth) {
			visitor(entity, depth);
			for (const Entity child : children(entity))
			{
				visit(child, depth + 1);
			}
		} };

		for (const Entity root : m_roots)
		{
			visit(root, 0);
		}
	}

	XMMATRIX XM_CALLCONV Scene::compute_world(Entity entity) const
	{
		XMMATRIX world{ m_registry.get<TransformComponent>(entity).matrix() };
		for (Entity ancestor{ parent(entity) }; ancestor != NULL_ENTITY; ancestor = parent(ancestor))
		{
			world = XMMatrixMultiply(world, m_registry.get<TransformComponent>(ancestor).matrix());
		}
		return world;
	}

	void Scene::update_world_transforms()
	{
		const std::function<void(Entity, FXMMATRIX)> update{ [&](Entity entity, FXMMATRIX parent_world) {
			const XMMATRIX world{ XMMatrixMultiply(m_registry.get<TransformComponent>(entity).matrix(), parent_world) };
			XMStoreFloat4x4(&m_registry.get<WorldTransformComponent>(entity).matrix, world);

			for (const Entity child : children(entity))
			{
				update(child, world);
			}
		} };

		for (const Entity root : m_roots)
		{
			update(root, XMMatrixIdentity());
		}
	}


	void Scene::set_asset_table(std::vector<LevelAssetEntry> assets)
	{
		m_assets.clear();
		for (LevelAssetEntry& entry : assets)
		{
			const Guid guid{ entry.guid };
			m_assets.emplace(guid, std::move(entry));
		}
	}

	const LevelAssetEntry* Scene::asset(const Guid& guid) const noexcept
	{
		const auto it{ m_assets.find(guid) };
		return it != m_assets.end() ? &it->second : nullptr;
	}

	Result<Assets::MeshRequest> Scene::mesh_request(const Guid& mesh) const
	{
		const LevelAssetEntry* entry{ asset(mesh) };
		if (!entry || entry->kind != AssetKind::Mesh)
		{
			return make_error_fmt(ErrorCode::ASSET_NOT_FOUND, "level '{}' has no mesh {} in its asset table", m_name, mesh.to_string());
		}

		return make_mesh_request(entry->guid, entry->path, entry->mesh.value_or(MeshImportSettings{}));
	}


	LevelDocument Scene::to_document() const
	{
		LevelDocument level{ .name = m_name };
		level.entities.reserve(m_ids.size());

		traverse([&](Entity entity, u32) {
			const TransformComponent& transform{ m_registry.get<TransformComponent>(entity) };
			const Entity              parent_entity{ parent(entity) };

			EntityData data{
				.id = id(entity),
				.name = name(entity),
				.transform = { .position = transform.position, .rotation = transform.rotation, .scale = transform.scale },
			};

			if (parent_entity != NULL_ENTITY)
			{
				data.parent = id(parent_entity);
			}

			if (const auto* mesh{ m_registry.try_get<MeshComponent>(entity) })
			{
				data.mesh = mesh->mesh;
			}

			level.entities.push_back(std::move(data));
		});

		return level;
	}

	Result<std::unique_ptr<Scene>> Scene::from_document(const LevelDocument& level)
	{
		RH_CHECK_QUIET(validate_level(level, nullptr));

		auto scene{ std::make_unique<Scene>(level.name) };

		for (const EntityData& data : level.entities)
		{
			const Entity entity{ scene->m_registry.create() };

			scene->m_ids.emplace(data.id, entity);
			scene->m_registry.emplace<IdComponent>(entity, data.id);
			scene->m_registry.emplace<NameComponent>(entity, data.name);
			scene->m_registry.emplace<TransformComponent>(entity, TransformComponent{
				.position = data.transform.position, .rotation = data.transform.rotation, .scale = data.transform.scale });
			scene->m_registry.emplace<WorldTransformComponent>(entity);
			scene->m_registry.emplace<HierarchyComponent>(entity);

			scene->attach(entity, data.parent ? scene->find(*data.parent) : NULL_ENTITY);

			if (data.mesh)
			{
				scene->m_registry.emplace<MeshComponent>(entity, *data.mesh);
			}
		}

		scene->set_asset_table(level.assets);
		scene->update_world_transforms();
		return scene;
	}


	Result<std::unique_ptr<Scene>> load_level_source(const std::filesystem::path& file, const AssetRegistry& registry)
	{
		RH_TRY_QUIET(LevelDocument level, read_level_json(file));
		RH_CHECK_QUIET(validate_level(level, &registry));

		level.assets.clear();
		for (const EntityData& entity : level.entities)
		{
			if (entity.mesh)
			{
				const AssetRecord& record{ *registry.find(*entity.mesh) };
				level.assets.push_back({ .guid = record.guid, .kind = record.meta.kind, .path = record.path, .mesh = record.meta.mesh, .texture = record.meta.texture });
			}
		}

		return Scene::from_document(level);
	}

	Status save_level_source(const Scene& scene, const std::filesystem::path& file, const AssetRegistry& registry)
	{
		const LevelDocument level{ scene.to_document() };
		RH_CHECK_QUIET(validate_level(level, &registry));
		RH_CHECK_QUIET(write_level_json(file, level));

		RH_LOG_INFO(Category::Assets, "saved level '{}' ({} entities) to '{}'", level.name, level.entities.size(), file.string());
		return success();
	}

	Result<std::unique_ptr<Scene>> load_level(Assets::AssetSystem& assets, const Assets::LevelRequest& request)
	{
		RH_TRY_QUIET(const std::vector<std::byte> payload, assets.load_level(request));
		RH_TRY_QUIET(const LevelDocument level, decode_level_beve(payload));
		RH_CHECK_QUIET(validate_level(level, nullptr));
		return Scene::from_document(level);
	}
}
