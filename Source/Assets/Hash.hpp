#pragma once

#include <Types.hpp>

#include <compare>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace Rhapsody::Assets
{
	struct Hash128
	{
		u64 low{};
		u64 high{};

		[[nodiscard]] constexpr bool is_zero() const noexcept { return low == 0 && high == 0; }
		[[nodiscard]] constexpr auto operator<=>(const Hash128&) const noexcept = default;

		[[nodiscard]] std::string to_hex() const;
		[[nodiscard]] static bool from_hex(std::string_view text, Hash128& out) noexcept;
	};

	static_assert(sizeof(Hash128) == 16 && std::is_trivially_copyable_v<Hash128>);

	[[nodiscard]] Hash128 hash_bytes(std::span<const std::byte> bytes) noexcept;

	class Hasher
	{
	public:
		Hasher() noexcept;
		~Hasher() noexcept;

		Hasher(const Hasher&) = delete;
		Hasher& operator=(const Hasher&) = delete;
		Hasher(Hasher&&) noexcept;
		Hasher& operator=(Hasher&&) noexcept;

		Hasher& add_bytes(const void* data, usize size) noexcept;
		Hasher& add_string(std::string_view text) noexcept;
		Hasher& add_hash(const Hash128& hash) noexcept;

		template <typename T> requires std::is_trivially_copyable_v<T>
		Hasher& add(const T& value) noexcept
		{
			return add_raw(&value, sizeof(T));
		}

		[[nodiscard]] Hash128 finish() const noexcept;

	private:
		Hasher& add_raw(const void* data, usize size) noexcept;

		struct State;
		std::unique_ptr<State> m_state{};
	};
}

template <>
struct std::hash<Rhapsody::Assets::Hash128>
{
	[[nodiscard]] std::size_t operator()(const Rhapsody::Assets::Hash128& hash) const noexcept
	{
		return static_cast<std::size_t>(hash.low ^ (hash.high * 0x9E3779B97F4A7C15ull));
	}
};
