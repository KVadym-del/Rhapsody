#include "MeshCooker.hpp"

#include <AssetTypes.hpp>
#include <MeshPacking.hpp>
#include <Log.hpp>

#include <meshoptimizer.h>

#include <DirectXCollision.h>
#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace Rhapsody::AssetCooker
{
	using namespace Assets;
	using namespace DirectX;

	namespace
	{
		using Log::Category;

		[[nodiscard]] XMVECTOR XM_CALLCONV any_perpendicular(FXMVECTOR n) noexcept
		{
			const XMVECTOR axis{ std::abs(XMVectorGetY(n)) < 0.99f ? g_XMIdentityR1 : g_XMIdentityR0 };
			return XMVector3Normalize(XMVector3Cross(axis, n));
		}

		void sanitize(ImportedPrimitive& primitive, u32& dropped)
		{
			const usize count{ primitive.positions.size() };

			if (primitive.normals.size() != count)  primitive.normals.clear();
			if (primitive.tangents.size() != count) primitive.tangents.clear();
			if (primitive.uvs.size() != count)      primitive.uvs.clear();
			if (primitive.colors.size() != count)   primitive.colors.clear();

			std::vector<u32> kept{};
			kept.reserve(primitive.indices.size());

			for (usize i{}; i + 2 < primitive.indices.size(); i += 3)
			{
				const u32 a{ primitive.indices[i] }, b{ primitive.indices[i + 1] }, c{ primitive.indices[i + 2] };
				if (a < count && b < count && c < count && a != b && b != c && a != c)
				{
					kept.insert(kept.end(), { a, b, c });
				}
				else
				{
					++dropped;
				}
			}

			primitive.indices = std::move(kept);
		}

		void weld_exact(ImportedPrimitive& primitive)
		{
			const usize count{ primitive.positions.size() };

			std::vector<meshopt_Stream> streams{ { primitive.positions.data(), sizeof(XMFLOAT3), sizeof(XMFLOAT3) } };
			if (!primitive.normals.empty())  streams.push_back({ primitive.normals.data(), sizeof(XMFLOAT3), sizeof(XMFLOAT3) });
			if (!primitive.tangents.empty()) streams.push_back({ primitive.tangents.data(), sizeof(XMFLOAT4), sizeof(XMFLOAT4) });
			if (!primitive.uvs.empty())      streams.push_back({ primitive.uvs.data(), sizeof(XMFLOAT2), sizeof(XMFLOAT2) });
			if (!primitive.colors.empty())   streams.push_back({ primitive.colors.data(), sizeof(XMFLOAT4), sizeof(XMFLOAT4) });

			std::vector<u32> remap(count);
			const usize unique{ meshopt_generateVertexRemapMulti(remap.data(), primitive.indices.data(), primitive.indices.size(), count, streams.data(), streams.size()) };

			if (unique == count)
			{
				return;
			}

			const auto apply{ [&]<typename T>(std::vector<T>& values) {
				if (values.empty())
				{
					return;
				}

				std::vector<T> welded(unique);
				meshopt_remapVertexBuffer(welded.data(), values.data(), count, sizeof(T), remap.data());
				values = std::move(welded);
			} };

			apply(primitive.positions);
			apply(primitive.normals);
			apply(primitive.tangents);
			apply(primitive.uvs);
			apply(primitive.colors);
			meshopt_remapIndexBuffer(primitive.indices.data(), primitive.indices.data(), primitive.indices.size(), remap.data());
		}

		void generate_flat_normals(ImportedPrimitive& primitive)
		{
			ImportedPrimitive flat{ .material = primitive.material };
			const usize       corners{ primitive.indices.size() };

			flat.positions.reserve(corners);
			flat.normals.reserve(corners);

			for (usize i{}; i < corners; i += 3)
			{
				const u32 index[3]{ primitive.indices[i], primitive.indices[i + 1], primitive.indices[i + 2] };

				const XMVECTOR p0{ XMLoadFloat3(&primitive.positions[index[0]]) };
				const XMVECTOR p1{ XMLoadFloat3(&primitive.positions[index[1]]) };
				const XMVECTOR p2{ XMLoadFloat3(&primitive.positions[index[2]]) };

				XMFLOAT3 normal{};
				XMStoreFloat3(&normal, XMVector3Normalize(XMVector3Cross(XMVectorSubtract(p1, p0), XMVectorSubtract(p2, p0))));

				for (const u32 source : index)
				{
					flat.positions.push_back(primitive.positions[source]);
					flat.normals.push_back(normal);
					if (!primitive.uvs.empty())      flat.uvs.push_back(primitive.uvs[source]);
					if (!primitive.colors.empty())   flat.colors.push_back(primitive.colors[source]);
					if (!primitive.tangents.empty()) flat.tangents.push_back(primitive.tangents[source]);
					flat.indices.push_back(static_cast<u32>(flat.indices.size()));
				}
			}

			primitive = std::move(flat);
		}

		void generate_tangents(ImportedPrimitive& primitive)
		{
			const usize count{ primitive.positions.size() };
			primitive.tangents.assign(count, XMFLOAT4{ 1.0f, 0.0f, 0.0f, 1.0f });

			if (primitive.uvs.empty())
			{
				for (usize v{}; v < count; ++v)
				{
					XMStoreFloat4(&primitive.tangents[v], XMVectorSetW(any_perpendicular(XMLoadFloat3(&primitive.normals[v])), 1.0f));
				}
				return;
			}

			std::vector<XMFLOAT3> tangent_sum(count, XMFLOAT3{});
			std::vector<XMFLOAT3> bitangent_sum(count, XMFLOAT3{});

			for (usize i{}; i < primitive.indices.size(); i += 3)
			{
				const u32 a{ primitive.indices[i] }, b{ primitive.indices[i + 1] }, c{ primitive.indices[i + 2] };

				const XMVECTOR p0{ XMLoadFloat3(&primitive.positions[a]) };
				const XMVECTOR e1{ XMVectorSubtract(XMLoadFloat3(&primitive.positions[b]), p0) };
				const XMVECTOR e2{ XMVectorSubtract(XMLoadFloat3(&primitive.positions[c]), p0) };

				const XMFLOAT2 uv0{ primitive.uvs[a] }, uv1{ primitive.uvs[b] }, uv2{ primitive.uvs[c] };
				const f32 du1{ uv1.x - uv0.x }, dv1{ uv1.y - uv0.y };
				const f32 du2{ uv2.x - uv0.x }, dv2{ uv2.y - uv0.y };

				const f32 det{ du1 * dv2 - du2 * dv1 };
				if (std::abs(det) < 1e-20f)
				{
					continue;
				}

				const f32 r{ 1.0f / det };
				const XMVECTOR dp_du{ XMVectorScale(XMVectorSubtract(XMVectorScale(e1, dv2), XMVectorScale(e2, dv1)), r) };
				const XMVECTOR dp_dv{ XMVectorScale(XMVectorSubtract(XMVectorScale(e2, du1), XMVectorScale(e1, du2)), r) };

				for (const u32 v : { a, b, c })
				{
					XMStoreFloat3(&tangent_sum[v], XMVectorAdd(XMLoadFloat3(&tangent_sum[v]), dp_du));
					XMStoreFloat3(&bitangent_sum[v], XMVectorAdd(XMLoadFloat3(&bitangent_sum[v]), dp_dv));
				}
			}

			for (usize v{}; v < count; ++v)
			{
				const XMVECTOR n{ XMLoadFloat3(&primitive.normals[v]) };
				const XMVECTOR t{ XMLoadFloat3(&tangent_sum[v]) };

				XMVECTOR orthogonal{ XMVectorSubtract(t, XMVectorScale(n, XMVectorGetX(XMVector3Dot(n, t)))) };
				orthogonal = XMVectorGetX(XMVector3LengthSq(orthogonal)) > 1e-20f ? XMVector3Normalize(orthogonal) : any_perpendicular(n);

				const f32 handedness{ XMVectorGetX(XMVector3Dot(XMVector3Cross(n, orthogonal), XMLoadFloat3(&bitangent_sum[v]))) < 0.0f ? 1.0f : -1.0f };
				XMStoreFloat4(&primitive.tangents[v], XMVectorSetW(orthogonal, handedness));
			}
		}

		void to_engine_space(ImportedPrimitive& primitive)
		{
			const XMVECTOR mirror{ XMVectorSet(1.0f, 1.0f, -1.0f, 1.0f) };

			for (XMFLOAT3& p : primitive.positions) XMStoreFloat3(&p, XMVectorMultiply(XMLoadFloat3(&p), mirror));
			for (XMFLOAT3& n : primitive.normals)   XMStoreFloat3(&n, XMVectorMultiply(XMLoadFloat3(&n), mirror));
			for (XMFLOAT4& t : primitive.tangents)  XMStoreFloat4(&t, XMVectorMultiply(XMLoadFloat4(&t), XMVectorSet(1.0f, 1.0f, -1.0f, -1.0f)));

			for (usize i{}; i < primitive.indices.size(); i += 3)
			{
				std::swap(primitive.indices[i + 1], primitive.indices[i + 2]);
			}
		}

		struct StringTable
		{
			std::string                          data{};
			std::unordered_map<std::string, u32> offsets{};

			u32 add(const std::string& text)
			{
				if (text.empty())
				{
					return INVALID_STRING;
				}

				if (const auto it{ offsets.find(text) }; it != offsets.end())
				{
					return it->second;
				}

				const u32 offset{ static_cast<u32>(data.size()) };
				data += text;
				data.push_back('\0');
				offsets.emplace(text, offset);
				return offset;
			}
		};

		struct SubmeshRange
		{
			u32 index_offset{};
			u32 index_count{};
			u32 material{};
		};
	}

	Result<std::vector<std::byte>> cook_mesh_payload(ImportedScene scene, const MeshCookSettings& settings)
	{
		u32  dropped{};
		bool has_colors{};

		for (ImportedPrimitive& primitive : scene.primitives)
		{
			sanitize(primitive, dropped);
			has_colors |= !primitive.colors.empty();
		}

		std::erase_if(scene.primitives, [](const ImportedPrimitive& p) { return p.indices.empty(); });

		if (scene.primitives.empty())
		{
			return make_error(ErrorCode::MESH_COOK_FAILED, "no valid triangles");
		}

		if (dropped != 0)
		{
			RH_LOG_WARN(Category::Assets, "dropped {} degenerate or out-of-range triangle(s)", dropped);
		}

		for (ImportedPrimitive& primitive : scene.primitives)
		{
			if (primitive.normals.empty())
			{
				generate_flat_normals(primitive);
			}

			weld_exact(primitive);

			if (primitive.tangents.empty())
			{
				generate_tangents(primitive);
			}

			if (primitive.uvs.empty())
			{
				primitive.uvs.assign(primitive.positions.size(), XMFLOAT2{});
			}

			if (has_colors && primitive.colors.empty())
			{
				primitive.colors.assign(primitive.positions.size(), XMFLOAT4{ 1.0f, 1.0f, 1.0f, 1.0f });
			}

			to_engine_space(primitive);
		}

		std::vector<XMFLOAT3>     positions{};
		std::vector<XMFLOAT3>     normals{};
		std::vector<XMFLOAT4>     tangents{};
		std::vector<XMFLOAT2>     uvs{};
		std::vector<XMFLOAT4>     colors{};
		std::vector<u32>          indices{};
		std::vector<SubmeshRange> ranges{};

		for (const ImportedPrimitive& primitive : scene.primitives)
		{
			const u32 base{ static_cast<u32>(positions.size()) };

			ranges.push_back({ .index_offset = static_cast<u32>(indices.size()), .index_count = static_cast<u32>(primitive.indices.size()), .material = primitive.material });

			positions.insert(positions.end(), primitive.positions.begin(), primitive.positions.end());
			normals.insert(normals.end(), primitive.normals.begin(), primitive.normals.end());
			tangents.insert(tangents.end(), primitive.tangents.begin(), primitive.tangents.end());
			uvs.insert(uvs.end(), primitive.uvs.begin(), primitive.uvs.end());
			colors.insert(colors.end(), primitive.colors.begin(), primitive.colors.end());

			for (const u32 index : primitive.indices)
			{
				indices.push_back(base + index);
			}
		}

		scene.primitives.clear();
		scene.primitives.shrink_to_fit();

		if (positions.size() > std::numeric_limits<u32>::max() / 2)
		{
			return make_error_fmt(ErrorCode::MESH_COOK_FAILED, "too many vertices ({})", positions.size());
		}

		BoundingBox bounds{};
		BoundingBox::CreateFromPoints(bounds, positions.size(), positions.data(), sizeof(XMFLOAT3));

		XMVECTOR uv_min{ XMVectorReplicate(std::numeric_limits<f32>::max()) };
		XMVECTOR uv_max{ XMVectorReplicate(-std::numeric_limits<f32>::max()) };
		for (const XMFLOAT2& uv : uvs)
		{
			uv_min = XMVectorMin(uv_min, XMLoadFloat2(&uv));
			uv_max = XMVectorMax(uv_max, XMLoadFloat2(&uv));
		}

		const XMVECTOR center{ XMLoadFloat3(&bounds.Center) };
		const XMVECTOR extents{ XMLoadFloat3(&bounds.Extents) };

		const VertexQuantization quantization{ VertexQuantization::from_bounds(
			XMVectorSubtract(center, extents), XMVectorAdd(center, extents), uv_min, uv_max) };

		const u32 attribute_stride{ has_colors ? MESH_ATTRIBUTE_STRIDE_WITH_COLOR : MESH_ATTRIBUTE_STRIDE };
		usize     vertex_count{ positions.size() };

		std::vector<PackedPosition> packed_positions(vertex_count);
		std::vector<std::byte>             packed_attributes(vertex_count * attribute_stride);

		for (usize v{}; v < vertex_count; ++v)
		{
			packed_positions[v] = pack_position(XMLoadFloat3(&positions[v]), tangents[v].w, quantization);

			const PackedAttributes attributes{ pack_attributes(XMLoadFloat3(&normals[v]), XMLoadFloat4(&tangents[v]), XMLoadFloat2(&uvs[v]), quantization) };
			std::memcpy(packed_attributes.data() + v * attribute_stride, &attributes, sizeof(attributes));

			if (has_colors)
			{
				PackedVector::XMUBYTEN4 color{};
				PackedVector::XMStoreUByteN4(&color, XMVectorSaturate(XMLoadFloat4(&colors[v])));
				std::memcpy(packed_attributes.data() + v * attribute_stride + sizeof(PackedAttributes), &color, sizeof(color));
			}
		}

		normals = {};
		tangents = {};
		uvs = {};
		colors = {};

		const auto remap_all{ [&](const std::vector<u32>& remap, usize new_count) {
			meshopt_remapIndexBuffer(indices.data(), indices.data(), indices.size(), remap.data());

			std::vector<PackedPosition> new_positions(new_count);
			meshopt_remapVertexBuffer(new_positions.data(), packed_positions.data(), vertex_count, sizeof(PackedPosition), remap.data());
			packed_positions = std::move(new_positions);

			std::vector<std::byte> new_attributes(new_count * attribute_stride);
			meshopt_remapVertexBuffer(new_attributes.data(), packed_attributes.data(), vertex_count, attribute_stride, remap.data());
			packed_attributes = std::move(new_attributes);

			std::vector<XMFLOAT3> new_float_positions(new_count);
			meshopt_remapVertexBuffer(new_float_positions.data(), positions.data(), vertex_count, sizeof(XMFLOAT3), remap.data());
			positions = std::move(new_float_positions);

			vertex_count = new_count;
		} };

		{
			const meshopt_Stream streams[]{
				{ packed_positions.data(), sizeof(PackedPosition), sizeof(PackedPosition) },
				{ packed_attributes.data(), attribute_stride, attribute_stride },
			};

			std::vector<u32> remap(vertex_count);
			const usize unique{ meshopt_generateVertexRemapMulti(remap.data(), indices.data(), indices.size(), vertex_count, streams, std::size(streams)) };
			remap_all(remap, unique);
		}

		for (const SubmeshRange& range : ranges)
		{
			u32* begin{ indices.data() + range.index_offset };
			meshopt_optimizeVertexCache(begin, begin, range.index_count, vertex_count);
			meshopt_optimizeOverdraw(begin, begin, range.index_count, &positions[0].x, vertex_count, sizeof(XMFLOAT3), 1.05f);
		}

		{
			std::vector<u32> remap(vertex_count);
			const usize used{ meshopt_optimizeVertexFetchRemap(remap.data(), indices.data(), indices.size(), vertex_count) };
			remap_all(remap, used);
		}

		const u32 lod0_index_count{ static_cast<u32>(indices.size()) };

		std::vector<MeshSubmesh> submeshes(ranges.size());
		std::vector<u32>         lod_indices{};

		for (usize s{}; s < ranges.size(); ++s)
		{
			const SubmeshRange& range{ ranges[s] };
			MeshSubmesh&        submesh{ submeshes[s] };

			submesh.material_index = range.material;
			submesh.lods[0] = { .index_offset = range.index_offset, .index_count = range.index_count, .error = 0.0f };
			submesh.lod_count = 1;

			XMVECTOR lo{ XMVectorReplicate(std::numeric_limits<f32>::max()) };
			XMVECTOR hi{ XMVectorReplicate(-std::numeric_limits<f32>::max()) };
			for (u32 i{}; i < range.index_count; ++i)
			{
				const XMVECTOR p{ XMLoadFloat3(&positions[indices[range.index_offset + i]]) };
				lo = XMVectorMin(lo, p);
				hi = XMVectorMax(hi, p);
			}
			XMStoreFloat3(&submesh.bounds_min, lo);
			XMStoreFloat3(&submesh.bounds_max, hi);

			if (!settings.generate_lods || range.index_count < 3 * 64)
			{
				continue;
			}

			const u32*       source{ indices.data() + range.index_offset };
			std::vector<u32> simplified(range.index_count);
			usize            previous{ range.index_count };

			for (u32 lod{ 1 }; lod < MESH_MAX_LODS; ++lod)
			{
				const usize target{ static_cast<usize>(range.index_count * std::pow(0.5, lod)) / 3 * 3 };
				f32         error{};

				const usize count{ meshopt_simplify(
					simplified.data(), source, range.index_count, &positions[0].x, vertex_count, sizeof(XMFLOAT3),
					target, settings.lod_target_error, 0, &error) };

				if (count < 3 || count > previous * 9 / 10)
				{
					break;
				}

				meshopt_optimizeVertexCache(simplified.data(), simplified.data(), count, vertex_count);

				submesh.lods[lod] = { .index_offset = lod0_index_count + static_cast<u32>(lod_indices.size()), .index_count = static_cast<u32>(count), .error = error };
				submesh.lod_count = lod + 1;
				lod_indices.insert(lod_indices.end(), simplified.begin(), simplified.begin() + static_cast<isize>(count));
				previous = count;
			}
		}

		indices.insert(indices.end(), lod_indices.begin(), lod_indices.end());

		StringTable               strings{};
		std::vector<MeshMaterial> materials{};

		for (const ImportedMaterial& imported : scene.materials)
		{
			MeshMaterial material{ imported.factors };
			material.name = strings.add(imported.name);

			for (u32 slot{}; slot < TEXTURE_SLOT_COUNT; ++slot)
			{
				material.textures[slot] = strings.add(imported.textures[slot]);
			}

			materials.push_back(material);
		}

		if (materials.empty())
		{
			materials.push_back(MeshMaterial{});
		}

		for (MeshSubmesh& submesh : submeshes)
		{
			submesh.material_index = std::min<u32>(submesh.material_index, static_cast<u32>(materials.size() - 1));
		}

		const bool index32{ vertex_count > std::numeric_limits<u16>::max() };

		MeshHeader header{
			.vertex_count = static_cast<u32>(vertex_count),
			.index_count = static_cast<u32>(indices.size()),
			.flags = (has_colors ? MeshFlags::VertexColors : MeshFlags::None) | (index32 ? MeshFlags::Index32 : MeshFlags::None),
			.encoding = settings.meshopt_encode ? MeshEncoding::Meshopt : MeshEncoding::Raw,
			.position_stride = MESH_POSITION_STRIDE,
			.attribute_stride = attribute_stride,
		};

		quantization.write_to(header);

		XMStoreFloat3(&header.bounds_min, XMVectorSubtract(center, extents));
		XMStoreFloat3(&header.bounds_max, XMVectorAdd(center, extents));

		BoundingSphere sphere{};
		BoundingSphere::CreateFromPoints(sphere, positions.size(), positions.data(), sizeof(XMFLOAT3));
		XMStoreFloat4(&header.bounding_sphere, XMVectorSetW(XMLoadFloat3(&sphere.Center), sphere.Radius));

		std::vector<std::byte> encoded_positions{};
		std::vector<std::byte> encoded_attributes{};
		std::vector<std::byte> encoded_indices{};

		if (settings.meshopt_encode)
		{
			encoded_positions.resize(meshopt_encodeVertexBufferBound(vertex_count, sizeof(PackedPosition)));
			encoded_positions.resize(meshopt_encodeVertexBuffer(reinterpret_cast<unsigned char*>(encoded_positions.data()), encoded_positions.size(), packed_positions.data(), vertex_count, sizeof(PackedPosition)));

			encoded_attributes.resize(meshopt_encodeVertexBufferBound(vertex_count, attribute_stride));
			encoded_attributes.resize(meshopt_encodeVertexBuffer(reinterpret_cast<unsigned char*>(encoded_attributes.data()), encoded_attributes.size(), packed_attributes.data(), vertex_count, attribute_stride));

			encoded_indices.resize(meshopt_encodeIndexBufferBound(indices.size(), vertex_count));
			encoded_indices.resize(meshopt_encodeIndexBuffer(reinterpret_cast<unsigned char*>(encoded_indices.data()), encoded_indices.size(), indices.data(), indices.size()));

			if (encoded_positions.empty() || encoded_attributes.empty() || encoded_indices.empty())
			{
				return make_error(ErrorCode::MESH_COOK_FAILED, "meshopt encoding failed");
			}
		}
		else
		{
			encoded_positions.resize(vertex_count * sizeof(PackedPosition));
			std::memcpy(encoded_positions.data(), packed_positions.data(), encoded_positions.size());
			encoded_attributes = packed_attributes;

			if (index32)
			{
				encoded_indices.resize(indices.size() * sizeof(u32));
				std::memcpy(encoded_indices.data(), indices.data(), encoded_indices.size());
			}
			else
			{
				encoded_indices.resize(indices.size() * sizeof(u16));
				for (usize i{}; i < indices.size(); ++i)
				{
					const u16 narrow{ static_cast<u16>(indices[i]) };
					std::memcpy(encoded_indices.data() + i * sizeof(u16), &narrow, sizeof(narrow));
				}
			}
		}

		u32 lod_total{};
		for (const MeshSubmesh& submesh : submeshes)
		{
			lod_total += submesh.lod_count;
		}

		RH_LOG_DEBUG(
			Category::Assets,
			"mesh: {} vertices, {} triangles (LOD 0), {} submeshes, {} LODs total, streams {} + {} + {} bytes",
			vertex_count, lod0_index_count / 3, submeshes.size(), lod_total,
			encoded_positions.size(), encoded_attributes.size(), encoded_indices.size()
		);

		return write_mesh_payload({
			.header = header,
			.positions = encoded_positions,
			.attributes = encoded_attributes,
			.indices = encoded_indices,
			.submeshes = submeshes,
			.materials = materials,
			.strings = strings.data,
		});
	}
}
