#pragma once

#include "Hash.hpp"

#include <Expected.hpp>

#include <cstring>
#include <filesystem>
#include <span>
#include <type_traits>
#include <string>
#include <string_view>
#include <vector>

namespace Rhapsody::Assets
{
	[[nodiscard]] Result<Hash128> hash_file(const std::filesystem::path& path);

	[[nodiscard]] constexpr std::string normalize_asset_string(std::string_view in);
	[[nodiscard]] std::filesystem::path normalize_asset_path(std::string_view path); // FOOKING inline!!! 

	class ByteWriter
	{
	public:
		[[nodiscard]] usize size() const noexcept { return m_bytes.size(); }
		[[nodiscard]] std::vector<std::byte>& bytes() noexcept { return m_bytes; }

		constexpr usize align(usize alignment)
		{
			const usize aligned{ (m_bytes.size() + alignment - 1) / alignment * alignment };
			m_bytes.resize(aligned, std::byte{});
			return aligned;
		}

		constexpr usize write(const void* data, usize size)
		{
			const usize offset{ m_bytes.size() };
			m_bytes.resize(offset + size);
			if (size != 0)
			{
				std::memcpy(m_bytes.data() + offset, data, size);
			}
			return offset;
		}

		template <typename T> requires std::is_trivially_copyable_v<T>
		constexpr usize write(const T& value)
		{
			return write(&value, sizeof(T));
		}

		template <typename T> requires std::is_trivially_copyable_v<T>
		constexpr usize write_span(std::span<const T> values)
		{
			return write(values.data(), values.size_bytes());
		}

		constexpr usize reserve(usize size)
		{
			const usize offset{ m_bytes.size() };
			m_bytes.resize(offset + size, std::byte{});
			return offset;
		}

		template <typename T> requires std::is_trivially_copyable_v<T>
		constexpr void patch(usize offset, const T& value)
		{
			std::memcpy(m_bytes.data() + offset, &value, sizeof(T));
		}

	private:
		std::vector<std::byte> m_bytes{};
	};

	template <typename T> requires std::is_trivially_copyable_v<T>
	[[nodiscard]] constexpr bool read_at(std::span<const std::byte> bytes, u64 offset, T& out) noexcept
	{
		if (offset > bytes.size() || bytes.size() - offset < sizeof(T))
		{
			return false;
		}

		std::memcpy(&out, bytes.data() + offset, sizeof(T));
		return true;
	}

	template <typename T> requires std::is_trivially_copyable_v<T>
	[[nodiscard]] constexpr bool read_array_at(std::span<const std::byte> bytes, u64 offset, u64 count, std::vector<T>& out)
	{
		if (count > (bytes.size() / (sizeof(T) ? sizeof(T) : 1)) || offset > bytes.size() || bytes.size() - offset < count * sizeof(T))
		{
			return false;
		}

		out.resize(static_cast<usize>(count));
		if (count != 0)
		{
			std::memcpy(out.data(), bytes.data() + offset, static_cast<usize>(count * sizeof(T)));
		}
		return true;
	}

	[[nodiscard]] constexpr inline bool range_in_bounds(std::span<const std::byte> bytes, u64 offset, u64 size) noexcept
	{
		return offset <= bytes.size() && bytes.size() - offset >= size;
	}
}
