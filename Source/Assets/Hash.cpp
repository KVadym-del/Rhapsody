#include "Hash.hpp"

#define XXH_INLINE_ALL
#include <xxhash.h>

namespace Rhapsody::Assets
{
	namespace
	{
		[[nodiscard]] Hash128 from_xxh(const XXH128_hash_t& value) noexcept
		{
			return { .low = value.low64, .high = value.high64 };
		}

		[[nodiscard]] constexpr i32 hex_value(char c) noexcept
		{
			if (c >= '0' && c <= '9') return c - '0';
			if (c >= 'a' && c <= 'f') return c - 'a' + 10;
			if (c >= 'A' && c <= 'F') return c - 'A' + 10;
			return -1;
		}
	}

	std::string Hash128::to_hex() const
	{
		static constexpr char DIGITS[]{ "0123456789abcdef" };

		std::string text(32, '0');
		for (u32 i{}; i < 16; ++i)
		{
			text[i] = DIGITS[(high >> ((15 - i) * 4)) & 0xF];
			text[16 + i] = DIGITS[(low >> ((15 - i) * 4)) & 0xF];
		}

		return text;
	}

	bool Hash128::from_hex(std::string_view text, Hash128& out) noexcept
	{
		if (text.size() != 32)
		{
			return false;
		}

		Hash128 result{};
		for (u32 i{}; i < 32; ++i)
		{
			const i32 digit{ hex_value(text[i]) };
			if (digit < 0)
			{
				return false;
			}

			u64& word{ i < 16 ? result.high : result.low };
			word = (word << 4) | static_cast<u64>(digit);
		}

		out = result;
		return true;
	}

	Hash128 hash_bytes(std::span<const std::byte> bytes) noexcept
	{
		return from_xxh(XXH3_128bits(bytes.data(), bytes.size()));
	}

	struct Hasher::State
	{
		XXH3_state_t xxh{};
	};

	Hasher::Hasher() noexcept : m_state{ new (std::nothrow) State{} }
	{
		if (m_state)
		{
			XXH3_128bits_reset(&m_state->xxh);
		}
	}

	Hasher::~Hasher() noexcept = default;
	Hasher::Hasher(Hasher&&) noexcept = default;
	Hasher& Hasher::operator=(Hasher&&) noexcept = default;

	Hasher& Hasher::add_raw(const void* data, usize size) noexcept
	{
		if (m_state && size != 0)
		{
			XXH3_128bits_update(&m_state->xxh, data, size);
		}

		return *this;
	}

	Hasher& Hasher::add_bytes(const void* data, usize size) noexcept
	{
		const u64 length{ size };
		add_raw(&length, sizeof(length));
		return add_raw(data, size);
	}

	Hasher& Hasher::add_string(std::string_view text) noexcept
	{
		return add_bytes(text.data(), text.size());
	}

	Hasher& Hasher::add_hash(const Hash128& hash) noexcept
	{
		return add_raw(&hash, sizeof(hash));
	}

	Hash128 Hasher::finish() const noexcept
	{
		return m_state ? from_xxh(XXH3_128bits_digest(&m_state->xxh)) : Hash128{};
	}
}
