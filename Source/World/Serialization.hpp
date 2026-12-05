#pragma once

#include "AssetRegistry.hpp"
#include "Guid.hpp"
#include "LevelFormat.hpp"
#include "Project.hpp"

#include <Expected.hpp>

#include <DirectXMath.h>

#include <glaze/beve.hpp>
#include <glaze/json.hpp>

#include <string_view>

template <>
struct glz::meta<Rhapsody::World::Guid>
{
	using T = Rhapsody::World::Guid;
	static constexpr auto value{ glz::custom<&T::read_text, &T::write_text> };
};

template <>
struct glz::meta<DirectX::XMFLOAT3>
{
	using T = DirectX::XMFLOAT3;
	static constexpr auto value{ glz::array(&T::x, &T::y, &T::z) };
};

template <>
struct glz::meta<DirectX::XMFLOAT4>
{
	using T = DirectX::XMFLOAT4;
	static constexpr auto value{ glz::array(&T::x, &T::y, &T::z, &T::w) };
};

template <>
struct glz::meta<Rhapsody::World::AssetKind>
{
	using enum Rhapsody::World::AssetKind;
	static constexpr auto value{ glz::enumerate(Mesh, Texture) };
};

template <>
struct glz::meta<Rhapsody::Assets::TextureUsage>
{
	using enum Rhapsody::Assets::TextureUsage;
	static constexpr auto value{ glz::enumerate(ColorSRGB, ColorLinear, Normal, Mask, Packed, HDR, Uncompressed) };
};

namespace Rhapsody::World::Detail
{
	struct PrettyJsonOptions : glz::opts
	{
		bool new_lines_in_arrays{ false };
	};

	inline constexpr PrettyJsonOptions JSON_WRITE{ { .prettify = true } };
	inline constexpr glz::opts JSON_READ{ .error_on_unknown_keys = false };
	inline constexpr glz::opts BEVE_READ{ .format = glz::BEVE, .error_on_unknown_keys = false };

	template <typename T>
	[[nodiscard]] Result<T> parse_json(std::string_view text, std::string_view source, ErrorCode code)
	{
		T value{};
		if (const auto error{ glz::read<JSON_READ>(value, text) })
		{
			return make_error_fmt(code, "{}: {}", source, glz::format_error(error, text));
		}
		return value;
	}

	template <typename T>
	[[nodiscard]] Result<std::string> to_json(const T& value, ErrorCode code)
	{
		std::string text{};
		if (const auto error{ glz::write<JSON_WRITE>(value, text) })
		{
			return make_error_fmt(code, "cannot serialise to JSON: {}", glz::format_error(error));
		}
		text.push_back('\n');
		return text;
	}
}
