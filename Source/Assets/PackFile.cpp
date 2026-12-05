#include "PackFile.hpp"
#include "Blob.hpp"

#include <algorithm>
#include <array>
#include <system_error>

namespace Rhapsody::Assets
{
	namespace
	{
		template <typename T>
		[[nodiscard]] std::span<const std::byte> bytes_of(const T& value) noexcept
		{
			return std::as_bytes(std::span{ &value, 1 });
		}
	}

	// =========================================================================================
	// Reader
	// =========================================================================================

	Result<std::unique_ptr<PackReader>> PackReader::open(const std::filesystem::path& path)
	{
		auto file{ FastIO::FileReader::open(path, FastIO::Access::Random) };
		if (!file)
		{
			if (file.error().is(std::errc::no_such_file_or_directory))
			{
				return make_error_fmt(ErrorCode::FILE_NOT_FOUND, file.error().cause(), "pack '{}' not found", path.string());
			}

			return make_error_fmt(ErrorCode::PACK_OPEN_FAILED, file.error().cause(), "cannot open pack '{}'", path.string());
		}

		std::unique_ptr<PackReader> reader{ new PackReader{} };
		reader->m_file = std::move(*file);

		const u64 file_size{ reader->m_file.size() };

		PackHeader header{};
		if (file_size < sizeof(header) || !reader->m_file.read_at(0, std::as_writable_bytes(std::span{ &header, 1 })) || header.magic != PACK_MAGIC)
		{
			return make_error_fmt(ErrorCode::PACK_OPEN_FAILED, "'{}' is not a pack file", path.string());
		}

		if (header.format_version != PACK_FORMAT_VERSION)
		{
			return make_error_fmt(ErrorCode::ASSET_VERSION_MISMATCH, "pack '{}' is v{}, expected v{}", path.string(), header.format_version, PACK_FORMAT_VERSION);
		}

		if (header.toc_size != u64{ header.entry_count } * sizeof(PackEntry) || header.toc_offset > file_size || file_size - header.toc_offset < header.toc_size)
		{
			return make_error_fmt(ErrorCode::CORRUPTED_FILE, "pack '{}' has a corrupt table of contents", path.string());
		}

		reader->m_entries.resize(header.entry_count);
		if (auto status{ reader->m_file.read_at(header.toc_offset, std::as_writable_bytes(std::span{ reader->m_entries })) }; !status)
		{
			return make_error_fmt(ErrorCode::PACK_OPEN_FAILED, status.error().cause(), "cannot read the table of contents of '{}'", path.string());
		}

		const bool sorted{ std::ranges::is_sorted(reader->m_entries, {}, &PackEntry::asset_id) };
		const bool in_bounds{ std::ranges::all_of(reader->m_entries, [&](const PackEntry& entry) {
			return entry.offset <= file_size && file_size - entry.offset >= entry.size && entry.size >= sizeof(BlobHeader);
		}) };

		if (!sorted || !in_bounds)
		{
			return make_error_fmt(ErrorCode::CORRUPTED_FILE, "pack '{}' has invalid entries", path.string());
		}

		return reader;
	}

	const PackEntry* PackReader::find(const Hash128& asset_id) const noexcept
	{
		const auto it{ std::ranges::lower_bound(m_entries, asset_id, {}, &PackEntry::asset_id) };
		return it != m_entries.end() && it->asset_id == asset_id ? &*it : nullptr;
	}

	Result<std::vector<std::byte>> PackReader::read(const Hash128& asset_id) const
	{
		const PackEntry* entry{ find(asset_id) };
		if (!entry)
		{
			return make_error_fmt(ErrorCode::ASSET_NOT_FOUND, "asset {} is not in pack '{}'", asset_id.to_hex(), path().string());
		}

		std::vector<std::byte> blob(static_cast<usize>(entry->size));
		if (auto status{ m_file.read_at(entry->offset, blob) }; !status)
		{
			return make_error_fmt(ErrorCode::LOAD_FILE_FAILED, status.error().cause(), "cannot read asset {} from '{}'", asset_id.to_hex(), path().string());
		}

		return blob;
	}

	// =========================================================================================
	// Writer
	// =========================================================================================

	Result<std::unique_ptr<PackWriter>> PackWriter::create(const std::filesystem::path& path)
	{
		auto file{ FastIO::FileWriter::create(path, { .create_directories = true, .durable = true }) };
		if (!file)
		{
			return make_error_fmt(ErrorCode::PACK_WRITE_FAILED, file.error().cause(), "cannot create pack '{}'", path.string());
		}

		std::unique_ptr<PackWriter> writer{ new PackWriter{} };
		writer->m_file = std::move(*file);

		if (auto status{ writer->m_file.append(bytes_of(PackHeader{})) }; !status)
		{
			return make_error_fmt(ErrorCode::PACK_WRITE_FAILED, status.error().cause(), "cannot write to pack '{}'", path.string());
		}

		return writer;
	}

	Status PackWriter::add(std::span<const std::byte> blob)
	{
		auto header{ read_blob_header(blob) };
		if (!header)
		{
			return std::unexpected(std::move(header).error());
		}

		if (!m_ids.insert(header->asset_id).second)
		{
			return success();
		}

		static constexpr std::array<std::byte, PACK_BLOB_ALIGNMENT> ZEROS{};
		const u64 offset{ m_file.size() };
		const u64 padding{ (PACK_BLOB_ALIGNMENT - offset % PACK_BLOB_ALIGNMENT) % PACK_BLOB_ALIGNMENT };

		Status status{ m_file.append(std::span{ ZEROS }.first(static_cast<usize>(padding))) };
		if (status)
		{
			status = m_file.append(blob);
		}

		if (!status)
		{
			m_ids.erase(header->asset_id);
			return make_error_fmt(ErrorCode::PACK_WRITE_FAILED, status.error().cause(), "cannot write asset {} to pack '{}'", header->asset_id.to_hex(), m_file.path().string());
		}

		m_entries.push_back({ .asset_id = header->asset_id, .offset = offset + padding, .size = blob.size(), .type = header->type });
		return success();
	}

	Status PackWriter::finish()
	{
		std::ranges::sort(m_entries, {}, &PackEntry::asset_id);

		const PackHeader header{
			.entry_count = static_cast<u32>(m_entries.size()),
			.toc_offset = m_file.size(),
			.toc_size = m_entries.size() * sizeof(PackEntry),
		};

		Status status{ m_file.append(std::as_bytes(std::span{ m_entries })) };
		if (status)
		{
			status = m_file.write_at(0, bytes_of(header));
		}

		if (status)
		{
			status = m_file.commit();
		}

		if (!status)
		{
			return make_error_fmt(ErrorCode::PACK_WRITE_FAILED, status.error().cause(), "cannot finalize pack '{}'", m_file.path().string());
		}

		return success();
	}
}
