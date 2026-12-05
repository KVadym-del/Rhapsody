#pragma once

#include "AssetRegistry.hpp"
#include "Guid.hpp"
#include "LevelFormat.hpp"

#include <AssetSystem.hpp>

#include <Expected.hpp>

#include <DirectXMath.h>

#include <entt/entity/registry.hpp>

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Rhapsody::World
{
	using Entity = entt::entity;
	inline constexpr Entity NULL_ENTITY{ entt::null };

	struct IdComponent
	{
		Guid id{};
	};

	struct NameComponent
	{
		std::string value{};
	};

	struct TransformComponent
	{
		DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4 rotation{ 0.0f, 0.0f, 0.0f, 1.0f };
		DirectX::XMFLOAT3 scale{ 1.0f, 1.0f, 1.0f };

		[[nodiscard]] DirectX::XMMATRIX XM_CALLCONV matrix() const noexcept;

		// roll Z, then pitch X, then yaw Y
		[[nodiscard]] static DirectX::XMFLOAT4 rotation_from_degrees(f32 pitch, f32 yaw, f32 roll) noexcept;
	};

	struct WorldTransformComponent
	{
		DirectX::XMFLOAT4X4 matrix{};
	};

	struct HierarchyComponent
	{
		Entity              parent{ NULL_ENTITY };
		std::vector<Entity> children{};
	};

	struct MeshComponent
	{
		Guid mesh{};
	};

	class Scene
	{
	public:
		explicit Scene(std::string name = "Untitled");

		Scene(const Scene&) = delete;
		Scene& operator=(const Scene&) = delete;

		Entity create(std::string_view name, Entity parent = NULL_ENTITY, const TransformComponent& transform = {});
		void   destroy(Entity entity);

		[[nodiscard]] Status set_parent(Entity child, Entity parent, bool keep_world_transform = true);

		void set_mesh(Entity entity, const Guid& mesh);
		void clear_mesh(Entity entity);
		void rename(Entity entity, std::string_view name);

		[[nodiscard]] bool                     valid(Entity entity) const noexcept { return m_registry.valid(entity); }
		[[nodiscard]] Entity                   find(const Guid& id) const noexcept;
		[[nodiscard]] Entity                   find_path(std::string_view path) const;
		[[nodiscard]] Entity                   parent(Entity entity) const;
		[[nodiscard]] std::span<const Entity>  children(Entity entity) const;
		[[nodiscard]] std::span<const Entity>  roots() const noexcept { return m_roots; }
		[[nodiscard]] const Guid&              id(Entity entity) const;
		[[nodiscard]] const std::string&       name(Entity entity) const;
		[[nodiscard]] TransformComponent&      transform(Entity entity);
		[[nodiscard]] const DirectX::XMFLOAT4X4& world(Entity entity) const;
		[[nodiscard]] usize                    entity_count() const noexcept { return m_ids.size(); }
		[[nodiscard]] const std::string&       level_name() const noexcept { return m_name; }

		void traverse(const std::function<void(Entity entity, u32 depth)>& visitor) const;

		void update_world_transforms();

		[[nodiscard]] entt::registry&       registry() noexcept { return m_registry; }
		[[nodiscard]] const entt::registry& registry() const noexcept { return m_registry; }

		void                                      set_asset_table(std::vector<LevelAssetEntry> assets);
		[[nodiscard]] const LevelAssetEntry*      asset(const Guid& guid) const noexcept;
		[[nodiscard]] Result<Assets::MeshRequest> mesh_request(const Guid& mesh) const;

		[[nodiscard]] LevelDocument                         to_document() const;
		[[nodiscard]] static Result<std::unique_ptr<Scene>> from_document(const LevelDocument& level);

	private:
		[[nodiscard]] DirectX::XMMATRIX XM_CALLCONV compute_world(Entity entity) const;
		void detach(Entity entity);
		void attach(Entity entity, Entity parent);

		entt::registry                         m_registry{};
		std::string                            m_name{};
		std::vector<Entity>                    m_roots{};
		std::unordered_map<Guid, Entity>       m_ids{};
		std::unordered_map<Guid, LevelAssetEntry> m_assets{};
	};


	[[nodiscard]] Result<std::unique_ptr<Scene>> load_level_source(const std::filesystem::path& file, const AssetRegistry& registry);
	[[nodiscard]] Status save_level_source(const Scene& scene, const std::filesystem::path& file, const AssetRegistry& registry);

	[[nodiscard]] Result<std::unique_ptr<Scene>> load_level(Assets::AssetSystem& assets, const Assets::LevelRequest& request);
}
