#pragma once

#include "Hash.hpp"

#include <Expected.hpp>

#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace Rhapsody::Assets
{
	class DerivedDataCache
	{
	public:
		explicit DerivedDataCache(std::filesystem::path directory);

		[[nodiscard]] const std::filesystem::path& directory() const noexcept { return m_directory; }

		[[nodiscard]] std::optional<std::vector<std::byte>> find(const Hash128& asset_id, const Hash128& cook_key) const;

		[[nodiscard]] std::optional<std::vector<std::byte>> find_any(const Hash128& asset_id) const;

		[[nodiscard]] Status store(
			const Hash128&                         asset_id,
			const Hash128&                         cook_key,
			std::span<const std::byte>             blob,
			std::span<const std::filesystem::path> dependencies
		);

	private:
		[[nodiscard]] std::filesystem::path entry_path(const Hash128& asset_id, std::string_view extension) const;

		std::filesystem::path m_directory{};
	};
}
