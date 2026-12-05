#pragma once

#include "Types.hpp"
#include "Expected.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <ranges>
#include <span>
#include <string_view>
#include <vector>

namespace Rhapsody::FastIO
{
	enum class Strategy : u8
	{
		Auto,
		Small,
		Medium,
		Mapped,
		Huge,
		Batch,
	};

	enum class Access : u8
	{
		Sequential,
		Random,
		Reuse,
	};

	enum class DirectIO : u8
	{
		Auto,
		Always,
		Never,
	};

	struct ReadOptions
	{
		Strategy strategy{ Strategy::Auto };
		Access   access{ Access::Sequential };
		DirectIO direct{ DirectIO::Auto };

		u64   small_max{ 64ull << 10 };
		u64   huge_min{ 256ull << 20 };
		u64   direct_min{ 4ull << 20 };
		usize batch_min_files{ 8 };
		usize chunk_size{ 2ull << 20 };
		u32   queue_depth{ 64 };
	};

	namespace Detail
	{
		struct Make;
	}

	class FileData
	{
	public:
		FileData() noexcept = default;
		FileData(FileData&& other) noexcept;
		FileData& operator=(FileData&& other) noexcept;
		FileData(const FileData&) = delete;
		FileData& operator=(const FileData&) = delete;
		~FileData();

	public:
		[[nodiscard]] std::byte*       data() noexcept { return m_data; }
		[[nodiscard]] const std::byte* data() const noexcept { return m_data; }
		[[nodiscard]] usize            size() const noexcept { return m_size; }
		[[nodiscard]] bool             empty() const noexcept { return m_size == 0; }

		[[nodiscard]] std::span<std::byte>       bytes() noexcept { return { m_data, m_size }; }
		[[nodiscard]] std::span<const std::byte> bytes() const noexcept { return { m_data, m_size }; }

		[[nodiscard]] std::string_view text() const noexcept
		{
			return { reinterpret_cast<const char*>(m_data), m_size };
		}

		[[nodiscard]] Strategy strategy() const noexcept { return m_strategy; }
		[[nodiscard]] bool     used_direct_io() const noexcept { return m_direct; }
		[[nodiscard]] bool     is_mapped() const noexcept { return m_kind == Kind::Mapped; }

	private:
		friend struct Detail::Make;

		enum class Kind : u8
		{
			Empty,
			Heap,
			Mapped,
		};

		void release() noexcept;

		std::byte* m_data{};
		usize      m_size{};
		usize      m_map_length{};
		Kind       m_kind{ Kind::Empty };
		Strategy   m_strategy{ Strategy::Auto };
		bool       m_direct{ false };
	};

	[[nodiscard]] Result<FileData> read(const std::filesystem::path& file);
	[[nodiscard]] Result<FileData> read(const std::filesystem::path& file, const ReadOptions& options);
	[[nodiscard]] Result<FileData> read(const std::filesystem::path& file, Access access);
	[[nodiscard]] Result<FileData> read(const std::filesystem::path& file, Strategy strategy);


	[[nodiscard]] std::vector<Result<FileData>> read(
		std::span<const std::filesystem::path> files,
		const ReadOptions&                     options = {}
	);
	[[nodiscard]] std::vector<Result<FileData>> read(
		std::initializer_list<std::filesystem::path> files,
		const ReadOptions&                           options = {}
	);
	template <std::ranges::input_range R>
		requires std::convertible_to<std::ranges::range_reference_t<R>, std::filesystem::path>
			&& (!std::convertible_to<R, std::filesystem::path>)
			&& (!std::convertible_to<R, std::span<const std::filesystem::path>>)
	[[nodiscard]] std::vector<Result<FileData>> read(R&& files, const ReadOptions& options = {})
	{
		std::vector<std::filesystem::path> paths{};

		if constexpr (std::ranges::sized_range<R>)
		{
			paths.reserve(std::ranges::size(files));
		}

		for (auto&& file : files)
		{
			paths.emplace_back(file);
		}

		return read(std::span<const std::filesystem::path>{ paths }, options);
	}

	struct WriteOptions
	{
		bool create_directories{ true };
		bool durable{ false };
	};

	[[nodiscard]] Status write(const std::filesystem::path& file, std::span<const std::byte> bytes, const WriteOptions& options = {});
	[[nodiscard]] Status write_atomic(const std::filesystem::path& file, std::span<const std::byte> bytes, const WriteOptions& options = {});
	[[nodiscard]] inline Status write(const std::filesystem::path& file, std::span<const u8> bytes, const WriteOptions& options = {})
	{
		return write(file, std::as_bytes(bytes), options);
	}
	[[nodiscard]] inline Status write(const std::filesystem::path& file, std::string_view text, const WriteOptions& options = {})
	{
		return write(file, std::as_bytes(std::span{ text }), options);
	}
	[[nodiscard]] inline Status write_atomic(const std::filesystem::path& file, std::span<const u8> bytes, const WriteOptions& options = {})
	{
		return write_atomic(file, std::as_bytes(bytes), options);
	}
	[[nodiscard]] inline Status write_atomic(const std::filesystem::path& file, std::string_view text, const WriteOptions& options = {})
	{
		return write_atomic(file, std::as_bytes(std::span{ text }), options);
	}

	class FileReader
	{
	public:
		FileReader() noexcept = default;
		FileReader(FileReader&& other) noexcept;
		FileReader& operator=(FileReader&& other) noexcept;
		FileReader(const FileReader&) = delete;
		FileReader& operator=(const FileReader&) = delete;
		~FileReader();

		[[nodiscard]] static Result<FileReader> open(const std::filesystem::path& file, Access access = Access::Random);

		[[nodiscard]] bool                         is_open() const noexcept { return m_handle != INVALID_HANDLE; }
		[[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }
		[[nodiscard]] u64                          size() const noexcept { return m_size; }

		[[nodiscard]] Status read_at(u64 offset, std::span<std::byte> out) const;

		void close() noexcept;

	private:
		static constexpr std::intptr_t INVALID_HANDLE{ -1 };

		std::filesystem::path m_path{};
		u64                   m_size{};
		std::intptr_t         m_handle{ INVALID_HANDLE };
	};

	class FileWriter
	{
	public:
		FileWriter() noexcept = default;
		FileWriter(FileWriter&& other) noexcept;
		FileWriter& operator=(FileWriter&& other) noexcept;
		FileWriter(const FileWriter&) = delete;
		FileWriter& operator=(const FileWriter&) = delete;
		~FileWriter();

		[[nodiscard]] static Result<FileWriter> create(const std::filesystem::path& file, const WriteOptions& options = {});

		[[nodiscard]] bool                         is_open() const noexcept { return m_handle != INVALID_HANDLE; }
		[[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }
		[[nodiscard]] u64                          size() const noexcept { return m_size; }

		[[nodiscard]] Status append(std::span<const std::byte> bytes);

		[[nodiscard]] Status write_at(u64 offset, std::span<const std::byte> bytes);

		[[nodiscard]] Status commit();

	private:
		static constexpr std::intptr_t INVALID_HANDLE{ -1 };

		void discard() noexcept;

		std::filesystem::path m_path{};
		std::filesystem::path m_temporary{};
		WriteOptions          m_options{};
		u64                   m_size{};
		std::intptr_t         m_handle{ INVALID_HANDLE };
	};

	[[nodiscard]] Strategy choose(u64 size, const ReadOptions& options = {}) noexcept;

	[[nodiscard]] bool ring_available() noexcept;

	[[nodiscard]] std::string_view to_string(Strategy strategy) noexcept;

	[[nodiscard]] constexpr std::string_view format_as(Strategy strategy) noexcept
	{
		switch (strategy)
		{
			case Strategy::Auto:   return "auto";
			case Strategy::Small:  return "small";
			case Strategy::Medium: return "medium";
			case Strategy::Mapped: return "mapped";
			case Strategy::Huge:   return "huge";
			case Strategy::Batch:  return "batch";
		}

		return "?";
	}
}
