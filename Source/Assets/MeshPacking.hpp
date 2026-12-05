#pragma once

#include "AssetFormat.hpp"

#include <DirectXMath.h>
#include <DirectXPackedVector.h>

#include <algorithm>
#include <cmath>

namespace Rhapsody::Assets
{
	struct PackedPosition
	{
		DirectX::PackedVector::XMUSHORTN4 value{};
	};

	struct PackedAttributes
	{
		DirectX::PackedVector::XMSHORTN2  normal{};
		DirectX::PackedVector::XMSHORTN2  tangent{};
		DirectX::PackedVector::XMUSHORTN2 uv{};
	};

	struct PackedAttributesWithColor
	{
		PackedAttributes                 base{};
		DirectX::PackedVector::XMUBYTEN4 color{};
	};

	static_assert(sizeof(PackedPosition) == MESH_POSITION_STRIDE);
	static_assert(sizeof(PackedAttributes) == MESH_ATTRIBUTE_STRIDE);
	static_assert(sizeof(PackedAttributesWithColor) == MESH_ATTRIBUTE_STRIDE_WITH_COLOR);

	[[nodiscard]] inline DirectX::XMVECTOR XM_CALLCONV oct_encode(DirectX::FXMVECTOR unit) noexcept
	{
		using namespace DirectX;

		const XMVECTOR l1{ XMVector3Dot(XMVectorAbs(unit), g_XMOne) };
		XMVECTOR       p{ XMVectorDivide(unit, XMVectorMax(l1, XMVectorReplicate(1e-20f))) };

		if (XMVectorGetZ(p) < 0.0f)
		{
			// Fold the lower hemisphere over the diagonals: xy = (1 - |yx|) * sign(xy), sign(0) = +1.
			const XMVECTOR yx{ XMVectorSwizzle<XM_SWIZZLE_Y, XM_SWIZZLE_X, XM_SWIZZLE_Z, XM_SWIZZLE_W>(p) };
			const XMVECTOR folded{ XMVectorSubtract(g_XMOne, XMVectorAbs(yx)) };
			const XMVECTOR sign{ XMVectorSelect(g_XMNegativeOne, g_XMOne, XMVectorGreaterOrEqual(p, g_XMZero)) };
			p = XMVectorMultiply(folded, sign);
		}

		return XMVectorSetZ(XMVectorSetW(p, 0.0f), 0.0f);
	}

	[[nodiscard]] inline DirectX::XMVECTOR XM_CALLCONV oct_decode(DirectX::FXMVECTOR encoded) noexcept
	{
		using namespace DirectX;

		const f32 x{ XMVectorGetX(encoded) };
		const f32 y{ XMVectorGetY(encoded) };
		XMVECTOR  v{ XMVectorSet(x, y, 1.0f - std::abs(x) - std::abs(y), 0.0f) };

		const f32 t{ std::max(-XMVectorGetZ(v), 0.0f) };
		v = XMVectorSetX(v, x + (x >= 0.0f ? -t : t));
		v = XMVectorSetY(v, XMVectorGetY(v) + (y >= 0.0f ? -t : t));
		return XMVector3Normalize(v);
	}

	struct VertexQuantization
	{
		DirectX::XMFLOAT3 position_scale{ 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT3 position_offset{};
		DirectX::XMFLOAT2 uv_scale{ 1.0f, 1.0f };
		DirectX::XMFLOAT2 uv_offset{};

		[[nodiscard]] static VertexQuantization from_bounds(
			DirectX::FXMVECTOR position_min, DirectX::FXMVECTOR position_max,
			DirectX::FXMVECTOR uv_min, DirectX::GXMVECTOR uv_max
		) noexcept
		{
			using namespace DirectX;

			const auto safe_extent{ [](FXMVECTOR lo, FXMVECTOR hi) {
				const XMVECTOR extent{ XMVectorSubtract(hi, lo) };
				return XMVectorSelect(extent, g_XMOne, XMVectorLessOrEqual(extent, XMVectorReplicate(1e-12f)));
			} };

			VertexQuantization q{};
			XMStoreFloat3(&q.position_scale, safe_extent(position_min, position_max));
			XMStoreFloat3(&q.position_offset, position_min);
			XMStoreFloat2(&q.uv_scale, safe_extent(uv_min, uv_max));
			XMStoreFloat2(&q.uv_offset, uv_min);
			return q;
		}

		void write_to(MeshHeader& header) const noexcept
		{
			header.position_scale = position_scale;
			header.position_offset = position_offset;
			header.uv_scale = uv_scale;
			header.uv_offset = uv_offset;
		}
	};

	[[nodiscard]] inline PackedPosition XM_CALLCONV pack_position(
		DirectX::FXMVECTOR position, f32 tangent_sign, const VertexQuantization& q
	) noexcept
	{
		using namespace DirectX;

		const XMVECTOR normalized{ XMVectorDivide(
			XMVectorSubtract(position, XMLoadFloat3(&q.position_offset)),
			XMLoadFloat3(&q.position_scale)) };

		PackedPosition packed{};
		PackedVector::XMStoreUShortN4(&packed.value, XMVectorSetW(XMVectorSaturate(normalized), tangent_sign < 0.0f ? 0.0f : 1.0f));
		return packed;
	}

	[[nodiscard]] inline PackedAttributes XM_CALLCONV pack_attributes(
		DirectX::FXMVECTOR normal, DirectX::FXMVECTOR tangent, DirectX::FXMVECTOR uv, const VertexQuantization& q
	) noexcept
	{
		using namespace DirectX;

		const XMVECTOR uv_normalized{ XMVectorDivide(XMVectorSubtract(uv, XMLoadFloat2(&q.uv_offset)), XMLoadFloat2(&q.uv_scale)) };

		PackedAttributes packed{};
		PackedVector::XMStoreShortN2(&packed.normal, oct_encode(XMVector3Normalize(normal)));
		PackedVector::XMStoreShortN2(&packed.tangent, oct_encode(XMVector3Normalize(tangent)));
		PackedVector::XMStoreUShortN2(&packed.uv, XMVectorSaturate(uv_normalized));
		return packed;
	}
}
