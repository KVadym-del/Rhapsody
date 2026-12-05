#pragma once

#include "AssetFormat.hpp"

#include <Expected.hpp>
#include <FastIO.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <unordered_set>
#include <vector>

namespace Rhapsody::Assets
{
	class PackReader
	{
	public:
		PackReader(const PackReader&) = delete;
		PackReader& operator=(const PackReader&) = delete;

		[[nodiscard]] static Result<std::unique_ptr<PackReader>> open(const std::filesystem::path& path);

		[[nodiscard]] const std::filesystem::path& path() const noexcept { return m_file.path(); }
		[[nodiscard]] std::span<const PackEntry>   entries() const noexcept { return m_entries; }
		[[nodiscard]] const PackEntry*             find(const Hash128& asset_id) const noexcept;
		[[nodiscard]] bool                         contains(const Hash128& asset_id) const noexcept { return find(asset_id) != nullptr; }

		[[nodiscard]] Result<std::vector<std::byte>> read(const Hash128& asset_id) const;

	private:
		PackReader() = default;

		FastIO::FileReader     m_file{};
		std::vector<PackEntry> m_entries{};
	};

	class PackWriter
	{
	public:
		PackWriter(const PackWriter&) = delete;
		PackWriter& operator=(const PackWriter&) = delete;

		[[nodiscard]] static Result<std::unique_ptr<PackWriter>> create(const std::filesystem::path& path);

		[[nodiscard]] Status add(std::span<const std::byte> blob);
		[[nodiscard]] Status finish();

		[[nodiscard]] usize entry_count() const noexcept { return m_entries.size(); }

	private:
		PackWriter() = default;

		FastIO::FileWriter          m_file{};
		std::vector<PackEntry>      m_entries{};
		std::unordered_set<Hash128> m_ids{};
	};
}
