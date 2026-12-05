#pragma once

#include <Hash.hpp>

#include <compare>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace Rhapsody::World
{
	struct Guid
	{
		Assets::Hash128 value{};

		[[nodiscard]] static Guid                generate();
		[[nodiscard]] static std::optional<Guid> parse(std::string_view text) noexcept;

		[[nodiscard]] constexpr bool is_valid() const noexcept { return !value.is_zero(); }
		[[nodiscard]] std::string    to_string() const { return value.to_hex(); }

		[[nodiscard]] constexpr auto operator<=>(const Guid&) const noexcept = default;

		void        read_text(const std::string& text) noexcept;
		std::string write_text() const { return to_string(); }
	};
}

template <>
struct std::hash<Rhapsody::World::Guid>
{
	[[nodiscard]] std::size_t operator()(const Rhapsody::World::Guid& guid) const noexcept
	{
		return std::hash<Rhapsody::Assets::Hash128>{}(guid.value);
	}
};
