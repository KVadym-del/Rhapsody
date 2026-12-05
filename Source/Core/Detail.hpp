#pragma once

#include "FastIO.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace Rhapsody::FastIO::Detail
{
	[[nodiscard]] std::byte* alloc_aligned(usize bytes, usize alignment) noexcept;
	void                     free_aligned(std::byte* pointer) noexcept;
	void                     unmap(std::byte* pointer, usize length) noexcept;

	struct FreeAligned
	{
		void operator()(std::byte* pointer) const noexcept { free_aligned(pointer); }
	};

	using AlignedBuffer = std::unique_ptr<std::byte, FreeAligned>;

	[[nodiscard]] constexpr u64 round_up(u64 value, u64 alignment) noexcept
	{
		return (value + alignment - 1) / alignment * alignment;
	}


	struct Make
	{
		[[nodiscard]] static FileData heap(AlignedBuffer buffer, usize size, Strategy strategy, bool direct) noexcept
		{
			FileData data{};
			data.m_data = buffer.release();
			data.m_size = size;
			data.m_kind = data.m_data ? FileData::Kind::Heap : FileData::Kind::Empty;
			data.m_strategy = strategy;
			data.m_direct = direct;
			return data;
		}

		[[nodiscard]] static FileData mapped(std::byte* pointer, usize size, usize map_length, Strategy strategy) noexcept
		{
			FileData data{};
			data.m_data = pointer;
			data.m_size = size;
			data.m_map_length = map_length;
			data.m_kind = FileData::Kind::Mapped;
			data.m_strategy = strategy;
			return data;
		}

		[[nodiscard]] static FileData empty(Strategy strategy) noexcept
		{
			FileData data{};
			data.m_strategy = strategy;
			return data;
		}
	};


	[[nodiscard]] std::string path_string(const std::filesystem::path& path);

	[[nodiscard]] inline std::error_code out_of_memory() noexcept
	{
		return std::make_error_code(std::errc::not_enough_memory);
	}

	[[nodiscard]] RHAPSODY_COLD std::unexpected<Error> io_error(
		std::error_code              cause,
		std::string_view             operation,
		const std::filesystem::path& path,
		ErrorCode                    fallback = ErrorCode::FILE_READ_FAILED,
		std::source_location         location = std::source_location::current()
	);


	[[nodiscard]] inline bool want_direct(const ReadOptions& options, Strategy label, u64 size) noexcept
	{
		switch (options.direct)
		{
			case DirectIO::Always: return true;
			case DirectIO::Never:  return false;
			case DirectIO::Auto:   return label == Strategy::Huge || size >= options.direct_min;
		}

		return false;
	}

	[[nodiscard]] inline u32 ring_chunk(const ReadOptions& options, usize alignment) noexcept
	{
		u64 chunk{ std::clamp<u64>(options.chunk_size, 64ull << 10, 64ull << 20) };
		chunk = std::max<u64>(chunk / alignment * alignment, alignment);
		return static_cast<u32>(chunk);
	}

	[[nodiscard]] inline u32 ring_depth(const ReadOptions& options) noexcept
	{
		return std::clamp<u32>(options.queue_depth, 2u, 4096u);
	}

	struct ChunkFile
	{
		u64              size{};
		u64              limit{};
		u64              next_offset{};
		u64              valid_end{};
		usize            alignment{ 4096 };
		bool             direct{ false };
		bool             sync_fallback{ false };
		u32              pending{};
		std::error_code  error{};
		std::string_view error_operation{ "read" };
		AlignedBuffer    buffer{};

		[[nodiscard]] bool all_submitted() const noexcept { return next_offset >= limit; }
		void               stop() noexcept { next_offset = limit; }

		void fail(std::error_code cause, std::string_view operation) noexcept
		{
			if (!error)
			{
				error = cause;
				error_operation = operation;
			}
		}
	};

	struct Resubmit
	{
		bool needed{ false };
		u64  offset{};
		u32  length{};
	};

	[[nodiscard]] inline Resubmit on_read_bytes(ChunkFile& file, u64 offset, u32 length, u64 got) noexcept
	{
		const u64 expected{ offset >= file.valid_end ? 0 : std::min<u64>(length, file.valid_end - offset) };

		if (got >= expected)
		{
			return {};
		}

		const bool can_resubmit{ got > 0 && (!file.direct || got % file.alignment == 0) };

		if (can_resubmit)
		{
			return { true, offset + got, static_cast<u32>(length - got) };
		}

		file.valid_end = std::min(file.valid_end, offset + got);
		file.stop();
		return {};
	}


	[[nodiscard]] Result<FileData> read_single(const std::filesystem::path& file, const ReadOptions& options);

	[[nodiscard]] Result<std::vector<Result<FileData>>> read_ring(
		std::span<const std::filesystem::path> files,
		const ReadOptions&                     options,
		Strategy                               label
	);

	[[nodiscard]] bool platform_ring_available() noexcept;


	constexpr usize PREALLOCATE_MIN{ 1ull << 20 };


	[[nodiscard]] std::filesystem::path temporary_path(const std::filesystem::path& file);

	[[nodiscard]] Status write_file(const std::filesystem::path& file, std::span<const std::byte> bytes, const WriteOptions& options);
	[[nodiscard]] Status replace_file(const std::filesystem::path& file, std::span<const std::byte> bytes, const WriteOptions& options);

	using NativeFile = std::intptr_t;

	[[nodiscard]] Result<NativeFile> open_reader(const std::filesystem::path& file, Access access, u64& size);
	[[nodiscard]] Status             native_read_at(NativeFile file, u64 offset, std::span<std::byte> out, const std::filesystem::path& path);

	[[nodiscard]] Result<NativeFile> create_temporary(const std::filesystem::path& temporary);
	[[nodiscard]] Status             native_write_at(NativeFile file, u64 offset, std::span<const std::byte> bytes, const std::filesystem::path& path);

	[[nodiscard]] Status commit_temporary(NativeFile file, const std::filesystem::path& temporary, const std::filesystem::path& target, const WriteOptions& options);
	void                 discard_temporary(NativeFile file, const std::filesystem::path& temporary) noexcept;

	void close_file(NativeFile file) noexcept;
}
