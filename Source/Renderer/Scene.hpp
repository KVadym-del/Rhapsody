#pragma once
#include "NRI.hpp"

#include <AssetSystem.hpp>
#include <AssetTypes.hpp>

#include <Types.hpp>
#include <Expected.hpp>

#include <memory>
#include <span>
#include <string_view>

namespace Rhapsody::Renderer
{
	class SceneAsset
	{
	public:
		[[nodiscard]] static Result<std::unique_ptr<SceneAsset>> load(Assets::AssetSystem* assets, std::string_view file);

		[[nodiscard]] static std::unique_ptr<SceneAsset> builtin_cube();

		[[nodiscard]] const Assets::MeshData&   mesh() const noexcept { return m_mesh; }
		[[nodiscard]] const Assets::MeshHeader& header() const noexcept { return m_mesh.header; }
		[[nodiscard]] bool                      has_vertex_colors() const noexcept { return Assets::has_flag(m_mesh.header.flags, Assets::MeshFlags::VertexColors); }

		[[nodiscard]] nri::IndexType index_type() const noexcept
		{
			return m_mesh.index32() ? nri::IndexType::UINT32 : nri::IndexType::UINT16;
		}

		[[nodiscard]] std::span<const std::byte> position_bytes() const noexcept { return m_mesh.positions; }
		[[nodiscard]] std::span<const std::byte> attribute_bytes() const noexcept { return m_mesh.attributes; }
		[[nodiscard]] std::span<const std::byte> index_bytes() const noexcept { return m_mesh.indices; }

		void release_cpu_data() noexcept
		{
			m_mesh.positions = {};
			m_mesh.attributes = {};
			m_mesh.indices = {};
		}

	private:
		SceneAsset() = default;

		Assets::MeshData m_mesh{};
	};
}
