#include "Scene.hpp"

#include <MeshPacking.hpp>

#include "../Core/Log.hpp"

#include <DirectXCollision.h>
#include <DirectXMath.h>

#include <array>
#include <cstring>

namespace Rhapsody::Renderer
{
	using namespace DirectX;
	using Log::Category;

	std::unique_ptr<SceneAsset> SceneAsset::builtin_cube()
	{
		// Unit cube, one color per face, already in engine space (left-handed, CCW front faces seen from outside).
		struct Face
		{
			XMFLOAT3 normal;
			XMFLOAT3 tangent;
			XMFLOAT4 color;
		};

		static constexpr std::array<Face, 6> FACES{ {
			{ {  1,  0,  0 }, {  0,  0,  1 }, { 0.90f, 0.30f, 0.25f, 1 } },
			{ { -1,  0,  0 }, {  0,  0, -1 }, { 0.25f, 0.75f, 0.35f, 1 } },
			{ {  0,  1,  0 }, {  1,  0,  0 }, { 0.30f, 0.45f, 0.95f, 1 } },
			{ {  0, -1,  0 }, {  1,  0,  0 }, { 0.95f, 0.85f, 0.30f, 1 } },
			{ {  0,  0,  1 }, { -1,  0,  0 }, { 0.80f, 0.35f, 0.85f, 1 } },
			{ {  0,  0, -1 }, {  1,  0,  0 }, { 0.30f, 0.85f, 0.85f, 1 } },
		} };

		const XMVECTOR lo{ XMVectorReplicate(-0.5f) };
		const XMVECTOR hi{ XMVectorReplicate(0.5f) };
		const Assets::VertexQuantization quantization{ Assets::VertexQuantization::from_bounds(lo, hi, g_XMZero, g_XMOne) };

		std::unique_ptr<SceneAsset> scene{ new SceneAsset{} };
		Assets::MeshData&           mesh{ scene->m_mesh };

		std::vector<Assets::PackedPosition>            positions{};
		std::vector<Assets::PackedAttributesWithColor> attributes{};
		std::vector<u16>                               indices{};

		for (const Face& face : FACES)
		{
			const XMVECTOR n{ XMLoadFloat3(&face.normal) };
			const XMVECTOR t{ XMLoadFloat3(&face.tangent) };
			const XMVECTOR b{ XMVector3Cross(n, t) };
			const u16      base{ static_cast<u16>(positions.size()) };

			static constexpr XMFLOAT2 CORNERS[4]{ { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };

			for (const XMFLOAT2& corner : CORNERS)
			{
				const XMVECTOR p{ XMVectorScale(XMVectorAdd(n, XMVectorAdd(XMVectorScale(t, corner.x), XMVectorScale(b, corner.y))), 0.5f) };
				const XMVECTOR uv{ XMVectorSet(corner.x * 0.5f + 0.5f, 0.5f - corner.y * 0.5f, 0, 0) };

				positions.push_back(Assets::pack_position(p, 1.0f, quantization));

				Assets::PackedAttributesWithColor attribute{ .base = Assets::pack_attributes(n, t, uv, quantization) };
				PackedVector::XMStoreUByteN4(&attribute.color, XMLoadFloat4(&face.color));
				attributes.push_back(attribute);
			}

			// Corners run counter-clockwise around n when viewed from outside in a left-handed space with b = n x t.
			for (const u16 i : { 0, 2, 1, 0, 3, 2 })
			{
				indices.push_back(static_cast<u16>(base + i));
			}
		}

		Assets::MeshHeader& header{ mesh.header };
		header.vertex_count = static_cast<u32>(positions.size());
		header.index_count = static_cast<u32>(indices.size());
		header.submesh_count = 1;
		header.material_count = 1;
		header.flags = Assets::MeshFlags::VertexColors;
		header.attribute_stride = Assets::MESH_ATTRIBUTE_STRIDE_WITH_COLOR;
		quantization.write_to(header);

		XMStoreFloat3(&header.bounds_min, lo);
		XMStoreFloat3(&header.bounds_max, hi);
		header.bounding_sphere = { 0.0f, 0.0f, 0.0f, std::sqrt(3.0f) * 0.5f };

		const auto bytes{ [](const auto& values) {
			std::vector<std::byte> out(values.size() * sizeof(values[0]));
			std::memcpy(out.data(), values.data(), out.size());
			return out;
		} };

		mesh.positions = bytes(positions);
		mesh.attributes = bytes(attributes);
		mesh.indices = bytes(indices);
		mesh.materials.push_back({});

		Assets::MeshSubmesh submesh{ .material_index = 0, .lod_count = 1 };
		submesh.lods[0] = { .index_offset = 0, .index_count = header.index_count };
		submesh.bounds_min = header.bounds_min;
		submesh.bounds_max = header.bounds_max;
		mesh.submeshes.push_back(submesh);

		return scene;
	}

	Result<std::unique_ptr<SceneAsset>> SceneAsset::load(Assets::AssetSystem* assets, std::string_view file)
	{
		if (file.empty() || !assets)
		{
			return builtin_cube();
		}

		auto mesh{ assets->load_mesh({ .path = std::string{ file } }) };
		if (!mesh)
		{
			RH_LOG_WARN(Category::Renderer, "scene '{}' unavailable, drawing the built-in cube instead: {:s}", file, mesh.error());
			return builtin_cube();
		}

		std::unique_ptr<SceneAsset> scene{ new SceneAsset{} };
		scene->m_mesh = std::move(*mesh);

		RH_LOG_INFO(
			Category::Renderer,
			"scene '{}': {} vertices, {} submeshes, {} materials",
			file,
			scene->m_mesh.header.vertex_count,
			scene->m_mesh.submeshes.size(),
			scene->m_mesh.materials.size()
		);

		return scene;
	}
}
