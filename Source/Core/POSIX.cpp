#if !defined(_WIN32)

#include "Detail.hpp"
#include "Log.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <deque>
#include <limits>

#if RHAPSODY_HAVE_LIBURING
#include <liburing.h>
#endif

namespace Rhapsody::FastIO::Detail
{
	namespace
	{
		namespace fs = std::filesystem;

		using Log::Category;

		constexpr usize MAX_BUFFER_SIZE{ std::numeric_limits<usize>::max() / 2 };

		[[nodiscard]] std::error_code posix_code(i32 error) noexcept
		{
			return { error, std::generic_category() };
		}

		class FileDescriptor
		{
		public:
			FileDescriptor() noexcept = default;

			explicit FileDescriptor(i32 descriptor) noexcept
				: m_descriptor{ descriptor }
			{}

			FileDescriptor(const FileDescriptor&) = delete;
			FileDescriptor& operator=(const FileDescriptor&) = delete;

			~FileDescriptor()
			{
				reset();
			}

			[[nodiscard]] i32  get() const noexcept { return m_descriptor; }
			[[nodiscard]] bool valid() const noexcept { return m_descriptor >= 0; }

			[[nodiscard]] i32 release() noexcept
			{
				return std::exchange(m_descriptor, -1);
			}

			void reset() noexcept
			{
				if (valid())
				{
					::close(m_descriptor);
				}

				m_descriptor = -1;
			}

		private:
			i32 m_descriptor{ -1 };
		};

		[[nodiscard]] i32 open_read(const fs::path& path, i32 extra_flags = 0) noexcept
		{
			i32 descriptor{};

			do
			{
				descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | extra_flags);
			}
			while (descriptor < 0 && errno == EINTR);

			return descriptor;
		}

		[[nodiscard]] Result<FileData> read_known(i32 descriptor, const fs::path& path, u64 size, usize chunk, Strategy label)
		{
			if (size > MAX_BUFFER_SIZE)
			{
				return io_error(posix_code(EFBIG), "read", path);
			}

			constexpr usize MAX_IO_SIZE{ 0x7ffff000 };

			const usize step{ chunk ? std::min(chunk, MAX_IO_SIZE) : MAX_IO_SIZE };

			AlignedBuffer buffer{ alloc_aligned(static_cast<usize>(size), 64) };

			if (!buffer)
			{
				return io_error(out_of_memory(), "allocate a buffer for", path);
			}

			usize done{};

			while (done < size)
			{
				const usize   want{ std::min<usize>(static_cast<usize>(size) - done, step) };
				const ssize_t got{ ::pread(descriptor, buffer.get() + done, want, static_cast<off_t>(done)) };

				if (got < 0)
				{
					if (errno == EINTR)
					{
						continue;
					}

					return io_error(errno_code(), "read", path);
				}

				if (got == 0)
				{
					break;
				}

				done += static_cast<usize>(got);
			}

			return Make::heap(std::move(buffer), done, label, false);
		}

		[[nodiscard]] Result<FileData> read_until_eof(i32 descriptor, const fs::path& path, Strategy label)
		{
			usize capacity{ 64ull << 10 };
			usize length{};

			AlignedBuffer buffer{ alloc_aligned(capacity, 64) };

			if (!buffer)
			{
				return io_error(out_of_memory(), "allocate a buffer for", path);
			}

			for (;;)
			{
				if (length == capacity)
				{
					AlignedBuffer bigger{ alloc_aligned(capacity * 2, 64) };

					if (!bigger)
					{
						return io_error(out_of_memory(), "allocate a buffer for", path);
					}

					std::memcpy(bigger.get(), buffer.get(), length);
					buffer = std::move(bigger);
					capacity *= 2;
				}

				const ssize_t got{ ::read(descriptor, buffer.get() + length, capacity - length) };

				if (got < 0)
				{
					if (errno == EINTR)
					{
						continue;
					}

					return io_error(errno_code(), "read", path);
				}

				if (got == 0)
				{
					break;
				}

				length += static_cast<usize>(got);
			}

			return Make::heap(std::move(buffer), length, label, false);
		}

		[[nodiscard]] Result<FileData> map_file(i32 descriptor, const fs::path& path, u64 size, Access access)
		{
			if (size > std::numeric_limits<usize>::max())
			{
				return io_error(posix_code(EFBIG), "map", path, ErrorCode::FILE_MAP_FAILED);
			}

			i32 flags{ MAP_PRIVATE };

#ifdef MAP_POPULATE
			if (access == Access::Reuse)
			{
				flags |= MAP_POPULATE;
			}
#endif

			void* mapping{ ::mmap(nullptr, size, PROT_READ | PROT_WRITE, flags, descriptor, 0) };

			if (mapping == MAP_FAILED)
			{
				return io_error(errno_code(), "map", path, ErrorCode::FILE_MAP_FAILED);
			}

			const i32 advice{
				access == Access::Random  ? MADV_RANDOM
				: access == Access::Reuse ? MADV_WILLNEED
										  : MADV_SEQUENTIAL
			};

			::madvise(mapping, size, advice);

			return Make::mapped(static_cast<std::byte*>(mapping), static_cast<usize>(size), static_cast<usize>(size), Strategy::Mapped);
		}

		[[nodiscard]] Result<FileData> read_buffered(const fs::path& path, const ReadOptions& options)
		{
			const FileDescriptor descriptor{ open_read(path) };

			if (!descriptor.valid())
			{
				return io_error(errno_code(), "open", path);
			}

			struct stat status{};

			if (::fstat(descriptor.get(), &status) != 0)
			{
				return io_error(errno_code(), "stat", path);
			}

			if (S_ISDIR(status.st_mode))
			{
				return io_error(posix_code(EISDIR), "read", path);
			}

			if (!S_ISREG(status.st_mode) || status.st_size == 0)
			{
				return read_until_eof(descriptor.get(), path, Strategy::Small);
			}

			const auto size{ static_cast<u64>(status.st_size) };

			if (size <= options.small_max)
			{
				return read_known(descriptor.get(), path, size, 0, Strategy::Small);
			}

			::posix_fadvise(descriptor.get(), 0, 0, POSIX_FADV_SEQUENTIAL);
			return read_known(descriptor.get(), path, size, options.chunk_size, Strategy::Medium);
		}
	}

	// ---- writing ------------------------------------------------------------------------------
	namespace
	{
		[[nodiscard]] i32 open_write(const fs::path& path, i32 flags) noexcept
		{
			i32 descriptor{};

			do
			{
				descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | flags, 0666);
			}
			while (descriptor < 0 && errno == EINTR);

			return descriptor;
		}

		[[nodiscard]] Status write_all(i32 descriptor, std::span<const std::byte> bytes, const fs::path& path)
		{
#if defined(__linux__) && defined(FALLOC_FL_KEEP_SIZE)
			if (bytes.size() >= PREALLOCATE_MIN)
			{
				::fallocate(descriptor, FALLOC_FL_KEEP_SIZE, 0, static_cast<off_t>(bytes.size())); // best effort
			}
#endif

			constexpr usize MAX_IO_SIZE{ 0x7ffff000 };

			usize done{};

			while (done < bytes.size())
			{
				const ssize_t written{ ::write(descriptor, bytes.data() + done, std::min(bytes.size() - done, MAX_IO_SIZE)) };

				if (written < 0)
				{
					if (errno == EINTR)
					{
						continue;
					}

					return io_error(errno_code(), "write", path, ErrorCode::FILE_WRITE_FAILED);
				}

				if (written == 0)
				{
					return io_error(posix_code(EIO), "write", path, ErrorCode::FILE_WRITE_FAILED);
				}

				done += static_cast<usize>(written);
			}

			return success();
		}

		[[nodiscard]] i32 sync_data(i32 descriptor) noexcept
		{
#if defined(__APPLE__)
			return ::fcntl(descriptor, F_FULLFSYNC) == -1 ? ::fsync(descriptor) : 0;
#else
			return ::fdatasync(descriptor);
#endif
		}

		[[nodiscard]] Status finish_write(FileDescriptor& descriptor, const fs::path& path, const WriteOptions& options)
		{
			if (options.durable && sync_data(descriptor.get()) != 0)
			{
				return io_error(errno_code(), "flush", path, ErrorCode::FILE_WRITE_FAILED);
			}

			if (::close(descriptor.release()) != 0 && errno != EINTR)
			{
				return io_error(errno_code(), "close", path, ErrorCode::FILE_WRITE_FAILED);
			}

			return success();
		}

		void sync_directory(const fs::path& file) noexcept
		{
			const fs::path directory{ file.has_parent_path() ? file.parent_path() : fs::path{ "." } };

			const FileDescriptor descriptor{ ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC) };

			if (descriptor.valid())
			{
				::fsync(descriptor.get());
			}
		}
	}

	Status write_file(const fs::path& path, std::span<const std::byte> bytes, const WriteOptions& options)
	{
		FileDescriptor descriptor{ open_write(path, O_TRUNC) };

		if (!descriptor.valid())
		{
			return io_error(errno_code(), "create", path, ErrorCode::FILE_WRITE_FAILED);
		}

		RH_CHECK_QUIET(write_all(descriptor.get(), bytes, path));
		return finish_write(descriptor, path, options);
	}

	Status replace_file(const fs::path& path, std::span<const std::byte> bytes, const WriteOptions& options)
	{
		const fs::path temporary{ temporary_path(path) };

		FileDescriptor descriptor{ open_write(temporary, O_EXCL) };

		if (!descriptor.valid())
		{
			return io_error(errno_code(), "create", temporary, ErrorCode::FILE_WRITE_FAILED);
		}

		Status status{ write_all(descriptor.get(), bytes, temporary) };

		if (status)
		{
			status = finish_write(descriptor, temporary, options);
		}

		if (status && ::rename(temporary.c_str(), path.c_str()) != 0)
		{
			status = io_error(errno_code(), "replace", path, ErrorCode::FILE_WRITE_FAILED);
		}

		if (!status)
		{
			descriptor.reset();
			::unlink(temporary.c_str());
			return status;
		}

		if (options.durable)
		{
			sync_directory(path);
		}

		return success();
	}

	// ---- positional files (FileReader / FileWriter) ---------------------------------------------
	Result<NativeFile> open_reader(const fs::path& path, Access access, u64& size)
	{
		FileDescriptor descriptor{ open_read(path) };

		if (!descriptor.valid())
		{
			return io_error(errno_code(), "open", path);
		}

		struct stat info{};

		if (::fstat(descriptor.get(), &info) != 0)
		{
			return io_error(errno_code(), "query the size of", path);
		}

		if (S_ISDIR(info.st_mode))
		{
			return io_error(posix_code(EISDIR), "read", path);
		}

		if (!S_ISREG(info.st_mode))
		{
			return io_error(posix_code(ESPIPE), "read at an offset in", path);
		}

		size = static_cast<u64>(info.st_size);

#if defined(POSIX_FADV_RANDOM)
		const i32 advice{
			access == Access::Random       ? POSIX_FADV_RANDOM
			: access == Access::Sequential ? POSIX_FADV_SEQUENTIAL
										   : POSIX_FADV_NORMAL
		};

		::posix_fadvise(descriptor.get(), 0, 0, advice);
#else
		(void) access;
#endif

		return static_cast<NativeFile>(descriptor.release());
	}

	Status native_read_at(NativeFile file, u64 offset, std::span<std::byte> out, const fs::path& path)
	{
		constexpr usize MAX_IO_SIZE{ 0x7ffff000 };

		usize done{};

		while (done < out.size())
		{
			const ssize_t got{
				::pread(static_cast<i32>(file), out.data() + done, std::min(out.size() - done, MAX_IO_SIZE), static_cast<off_t>(offset + done))
			};

			if (got < 0)
			{
				if (errno == EINTR)
				{
					continue;
				}

				return io_error(errno_code(), "read", path);
			}

			if (got == 0)
			{
				return io_error(posix_code(EIO), "read past the end of", path);
			}

			done += static_cast<usize>(got);
		}

		return success();
	}

	Result<NativeFile> create_temporary(const fs::path& temporary)
	{
		FileDescriptor descriptor{ open_write(temporary, O_EXCL) };

		if (!descriptor.valid())
		{
			return io_error(errno_code(), "create", temporary, ErrorCode::FILE_WRITE_FAILED);
		}

		return static_cast<NativeFile>(descriptor.release());
	}

	Status native_write_at(NativeFile file, u64 offset, std::span<const std::byte> bytes, const fs::path& path)
	{
		constexpr usize MAX_IO_SIZE{ 0x7ffff000 };

		usize done{};

		while (done < bytes.size())
		{
			const ssize_t written{
				::pwrite(static_cast<i32>(file), bytes.data() + done, std::min(bytes.size() - done, MAX_IO_SIZE), static_cast<off_t>(offset + done))
			};

			if (written < 0)
			{
				if (errno == EINTR)
				{
					continue;
				}

				return io_error(errno_code(), "write", path, ErrorCode::FILE_WRITE_FAILED);
			}

			if (written == 0)
			{
				return io_error(posix_code(EIO), "write", path, ErrorCode::FILE_WRITE_FAILED);
			}

			done += static_cast<usize>(written);
		}

		return success();
	}

	Status commit_temporary(NativeFile file, const fs::path& temporary, const fs::path& target, const WriteOptions& options)
	{
		FileDescriptor descriptor{ static_cast<i32>(file) };

		Status status{ finish_write(descriptor, temporary, options) };

		if (status && ::rename(temporary.c_str(), target.c_str()) != 0)
		{
			status = io_error(errno_code(), "replace", target, ErrorCode::FILE_WRITE_FAILED);
		}

		if (!status)
		{
			descriptor.reset();
			::unlink(temporary.c_str());
			return status;
		}

		if (options.durable)
		{
			sync_directory(target);
		}

		return success();
	}

	void discard_temporary(NativeFile file, const fs::path& temporary) noexcept
	{
		::close(static_cast<i32>(file));
		::unlink(temporary.c_str());
	}

	void close_file(NativeFile file) noexcept
	{
		::close(static_cast<i32>(file));
	}

	void unmap(std::byte* pointer, usize length) noexcept
	{
		if (pointer)
		{
			::munmap(pointer, length);
		}
	}

	Result<FileData> read_single(const fs::path& path, const ReadOptions& options)
	{
		FileDescriptor descriptor{ open_read(path) };

		if (!descriptor.valid())
		{
			return io_error(errno_code(), "open", path);
		}

		struct stat status{};

		if (::fstat(descriptor.get(), &status) != 0)
		{
			return io_error(errno_code(), "stat", path);
		}

		if (S_ISDIR(status.st_mode))
		{
			return io_error(posix_code(EISDIR), "read", path);
		}

		if (!S_ISREG(status.st_mode) || status.st_size == 0)
		{
			return read_until_eof(descriptor.get(), path, Strategy::Small);
		}

		const auto size{ static_cast<u64>(status.st_size) };

		switch (choose(size, options))
		{
			case Strategy::Small:
				return read_known(descriptor.get(), path, size, 0, Strategy::Small);

			case Strategy::Mapped:
				return map_file(descriptor.get(), path, size, options.access);

			case Strategy::Huge:
			case Strategy::Batch:
				if (ring_available())
				{
					auto results{ read_ring(std::span<const fs::path>{ &path, 1 }, options, Strategy::Huge) };

					if (results)
					{
						return std::move(results->front());
					}

					RH_LOG_WARN(Category::Core, "FastIO ring read failed, falling back to buffered I/O: {}", results.error());
				}
				[[fallthrough]];

			case Strategy::Medium:
			case Strategy::Auto:
				::posix_fadvise(descriptor.get(), 0, 0, POSIX_FADV_SEQUENTIAL);
				return read_known(descriptor.get(), path, size, options.chunk_size, Strategy::Medium);
		}

		return Make::empty(Strategy::Auto);
	}

#if RHAPSODY_HAVE_LIBURING

	bool platform_ring_available() noexcept
	{
		io_uring ring{};

		if (io_uring_queue_init(4, &ring, 0) < 0)
		{
			return false;
		}

		bool available{ false };

		if (io_uring_probe* probe{ io_uring_get_probe_ring(&ring) })
		{
			available = io_uring_opcode_supported(probe, IORING_OP_STATX) &&
						io_uring_opcode_supported(probe, IORING_OP_OPENAT) &&
						io_uring_opcode_supported(probe, IORING_OP_READ) &&
						io_uring_opcode_supported(probe, IORING_OP_CLOSE);

			io_uring_free_probe(probe);
		}

		io_uring_queue_exit(&ring);
		return available;
	}

	namespace
	{
		class UringEngine
		{
		public:
			UringEngine(std::span<const fs::path> paths, const ReadOptions& options, Strategy label)
				: m_paths{ paths }
				, m_options{ options }
				, m_label{ label }
				, m_depth{ ring_depth(options) }
				, m_files(paths.size())
				, m_results(paths.size())
			{}

			~UringEngine()
			{
				if (!m_initialized)
				{
					return;
				}

				drain();

				for (auto& file : m_files)
				{
					if (file.descriptor >= 0)
					{
						::close(file.descriptor);
					}
				}

				io_uring_queue_exit(&m_ring);
			}

			UringEngine(const UringEngine&) = delete;
			UringEngine& operator=(const UringEngine&) = delete;

			[[nodiscard]] Status initialize()
			{
				if (const i32 result{ init_ring() }; result < 0)
				{
					return make_error_fmt(ErrorCode::IO_RING_FAILED, posix_code(-result), "io_uring_queue_init failed (depth {})", m_depth);
				}

				m_initialized = true;
				m_ops.resize(m_depth);
				m_free.reserve(m_depth);

				for (u32 index{ m_depth }; index-- > 0;)
				{
					m_free.push_back(index);
				}

				return success();
			}

			[[nodiscard]] Result<std::vector<Result<FileData>>> run()
			{
				while (m_done < m_files.size())
				{
					RH_CHECK_QUIET(fill());

					if (m_inflight == 0)
					{
						return make_error(ErrorCode::IO_RING_FAILED, "io_uring pipeline stalled");
					}

					const i32 result{ io_uring_submit_and_wait(&m_ring, 1) };

					if (result < 0 && result != -EINTR && result != -EAGAIN && result != -EBUSY)
					{
						return make_error(ErrorCode::IO_RING_FAILED, posix_code(-result), "io_uring_submit_and_wait failed");
					}

					reap();
				}

				return std::move(m_results);
			}

		private:
			enum class Kind : u8
			{
				Statx,
				Open,
				Read,
				Close,
			};

			struct Op
			{
				u32  file{};
				Kind kind{ Kind::Read };
				u64  offset{};
				u32  length{};
			};

			struct File : ChunkFile
			{
				i32          descriptor{ -1 };
				bool         closing{ false };
				struct statx stx{};
			};

			[[nodiscard]] i32 init_ring() noexcept
			{
				io_uring_params params{};

#if defined(IORING_SETUP_SINGLE_ISSUER) && defined(IORING_SETUP_DEFER_TASKRUN)
				params.flags = IORING_SETUP_SINGLE_ISSUER | IORING_SETUP_DEFER_TASKRUN;

				if (io_uring_queue_init_params(m_depth, &m_ring, &params) == 0)
				{
					return 0;
				}

				params = {};
#endif

#ifdef IORING_SETUP_COOP_TASKRUN
				params.flags = IORING_SETUP_COOP_TASKRUN;

				if (io_uring_queue_init_params(m_depth, &m_ring, &params) == 0)
				{
					return 0;
				}
#endif

				return io_uring_queue_init(m_depth, &m_ring, 0);
			}

			[[nodiscard]] Result<io_uring_sqe*> sqe()
			{
				io_uring_sqe* entry{ io_uring_get_sqe(&m_ring) };

				if (!entry)
				{
					io_uring_submit(&m_ring);
					entry = io_uring_get_sqe(&m_ring);

					if (!entry)
					{
						return make_error(ErrorCode::IO_RING_FAILED, "io_uring submission queue full");
					}
				}

				return entry;
			}

			void tag(io_uring_sqe* entry, const Op& op)
			{
				const u32 slot{ m_free.back() };
				m_free.pop_back();
				m_ops[slot] = op;
				io_uring_sqe_set_data64(entry, slot);
				++m_inflight;
			}

			[[nodiscard]] Status fill()
			{
				while (!m_free.empty())
				{
					if (!m_retry.empty())
					{
						const Op op{ m_retry.front() };
						m_retry.pop_front();
						RH_CHECK_QUIET(submit_read(op));
						continue;
					}

					if (!m_want.empty())
					{
						const u32 index{ m_want.front() };
						m_want.pop_front();
						RH_CHECK_QUIET(submit_control(index));
						continue;
					}

					if (!m_reading.empty())
					{
						const u32 index{ m_reading.front() };
						File&     file{ m_files[index] };

						if (file.all_submitted())
						{
							m_reading.pop_front();
							continue;
						}

						const auto length{ static_cast<u32>(std::min<u64>(ring_chunk(m_options, file.alignment), file.limit - file.next_offset)) };

						RH_CHECK_QUIET(submit_read({ index, Kind::Read, file.next_offset, length }));
						file.next_offset += length;
						++file.pending;
						continue;
					}

					if (m_next_new < m_files.size() && m_active < m_depth)
					{
						++m_active;
						RH_CHECK_QUIET(submit_statx(static_cast<u32>(m_next_new++)));
						continue;
					}

					break;
				}

				return success();
			}

			[[nodiscard]] Status submit_statx(u32 index)
			{
				File& file{ m_files[index] };

				RH_TRY_QUIET(io_uring_sqe* const entry, sqe());

				u32 mask{ STATX_TYPE | STATX_SIZE };

#ifdef STATX_DIOALIGN
				mask |= STATX_DIOALIGN;
#endif

				io_uring_prep_statx(entry, AT_FDCWD, m_paths[index].c_str(), 0, mask, &file.stx);
				tag(entry, { index, Kind::Statx, 0, 0 });
				++file.pending;
				return success();
			}

			[[nodiscard]] Status submit_control(u32 index)
			{
				File& file{ m_files[index] };

				RH_TRY_QUIET(io_uring_sqe* const entry, sqe());

				if (file.closing)
				{
					io_uring_prep_close(entry, file.descriptor);
					tag(entry, { index, Kind::Close, 0, 0 });
				}
				else
				{
					const i32 flags{ O_RDONLY | O_CLOEXEC | (file.direct ? O_DIRECT : 0) };
					io_uring_prep_openat(entry, AT_FDCWD, m_paths[index].c_str(), flags, 0);
					tag(entry, { index, Kind::Open, 0, 0 });
				}

				++file.pending;
				return success();
			}

			[[nodiscard]] Status submit_read(const Op& op)
			{
				File& file{ m_files[op.file] };

				RH_TRY_QUIET(io_uring_sqe* const entry, sqe());

				io_uring_prep_read(entry, file.descriptor, file.buffer.get() + op.offset, op.length, op.offset);
				tag(entry, op);
				return success();
			}

			void reap()
			{
				io_uring_cqe* completion{};

				while (io_uring_peek_cqe(&m_ring, &completion) == 0)
				{
					const u64 user_data{ io_uring_cqe_get_data64(completion) };
					const i32 result{ completion->res };

					io_uring_cqe_seen(&m_ring, completion);
					handle(static_cast<u32>(user_data), result);
				}
			}

			void handle(u32 slot, i32 result)
			{
				const Op op{ m_ops[slot] };

				m_free.push_back(slot);
				--m_inflight;

				File& file{ m_files[op.file] };

				switch (op.kind)
				{
					case Kind::Statx:
						--file.pending;
						return on_statx(op.file, result);

					case Kind::Open:
						--file.pending;
						return on_open(op.file, result);

					case Kind::Read:
						return on_read(op, result);

					case Kind::Close:
						--file.pending;
						file.descriptor = -1;
						return finish(op.file);
				}
			}

			void on_statx(u32 index, i32 result)
			{
				File& file{ m_files[index] };

				if (result < 0)
				{
					file.fail(posix_code(-result), "stat");
					return finish(index);
				}

				if (S_ISDIR(file.stx.stx_mode))
				{
					file.fail(posix_code(EISDIR), "read");
					return finish(index);
				}

				if (!S_ISREG(file.stx.stx_mode) || file.stx.stx_size == 0 || file.stx.stx_size > MAX_BUFFER_SIZE)
				{
					file.sync_fallback = true;
					return finish(index);
				}

				file.size = file.stx.stx_size;
				file.direct = want_direct(m_options, m_label, file.size);
				file.alignment = 4096;

#ifdef STATX_DIOALIGN
				if (file.direct && (file.stx.stx_mask & STATX_DIOALIGN))
				{
					if (file.stx.stx_dio_offset_align == 0)
					{
						file.direct = false;
					}
					else
					{
						file.alignment = std::max<usize>({ 4096u, file.stx.stx_dio_offset_align, file.stx.stx_dio_mem_align });
					}
				}
#endif

				m_want.push_back(index);
			}

			void on_open(u32 index, i32 result)
			{
				File& file{ m_files[index] };

				if (result < 0)
				{
					if (result == -EINVAL && file.direct)
					{
						file.direct = false;
						m_want.push_back(index);
						return;
					}

					file.fail(posix_code(-result), "open");
					return finish(index);
				}

				file.descriptor = result;
				file.limit = file.direct ? round_up(file.size, file.alignment) : file.size;
				file.valid_end = file.size;
				file.buffer.reset(alloc_aligned(static_cast<usize>(file.limit), file.direct ? file.alignment : 64));

				if (!file.buffer)
				{
					file.fail(out_of_memory(), "allocate a buffer for");
					file.stop();
					return maybe_close(index);
				}

				m_reading.push_back(index);
			}

			void on_read(const Op& op, i32 result)
			{
				File& file{ m_files[op.file] };

				if (result == -EAGAIN || result == -EINTR)
				{
					m_retry.push_back(op);
					return;
				}

				if (result < 0)
				{
					--file.pending;

					if (result == -EINVAL && file.direct)
					{
						file.sync_fallback = true;
					}
					else
					{
						file.fail(posix_code(-result), "read");
					}

					file.stop();
					return maybe_close(op.file);
				}

				if (const Resubmit resubmit{ on_read_bytes(file, op.offset, op.length, static_cast<u64>(result)) }; resubmit.needed)
				{
					m_retry.push_back({ op.file, Kind::Read, resubmit.offset, resubmit.length });
					return;
				}

				--file.pending;
				maybe_close(op.file);
			}

			void maybe_close(u32 index)
			{
				File& file{ m_files[index] };

				if (file.pending == 0 && file.all_submitted() && !file.closing)
				{
					file.closing = true;
					m_want.push_back(index);
				}
			}

			void finish(u32 index)
			{
				File& file{ m_files[index] };

				if (file.error)
				{
					m_results[index] = io_error(file.error, file.error_operation, m_paths[index]);
				}
				else if (file.sync_fallback)
				{
					m_results[index] = read_buffered(m_paths[index], m_options);
				}
				else
				{
					m_results[index] = Make::heap(std::move(file.buffer), static_cast<usize>(file.valid_end), m_label, file.direct);
				}

				file.buffer.reset();
				--m_active;
				++m_done;
			}

			void drain() noexcept
			{
				while (m_inflight > 0)
				{
					const i32 result{ io_uring_submit_and_wait(&m_ring, 1) };

					if (result < 0 && result != -EINTR && result != -EAGAIN && result != -EBUSY)
					{
						break;
					}

					io_uring_cqe* completion{};

					while (m_inflight > 0 && io_uring_peek_cqe(&m_ring, &completion) == 0)
					{
						io_uring_cqe_seen(&m_ring, completion);
						--m_inflight;
					}
				}
			}

			std::span<const fs::path>     m_paths;
			const ReadOptions&            m_options;
			Strategy                      m_label;
			u32                           m_depth;
			io_uring                      m_ring{};
			bool                          m_initialized{ false };
			std::vector<File>             m_files;
			std::vector<Result<FileData>> m_results;
			std::vector<Op>               m_ops{};
			std::vector<u32>              m_free{};
			std::deque<u32>               m_want{};
			std::deque<u32>               m_reading{};
			std::deque<Op>                m_retry{};
			usize                         m_next_new{};
			usize                         m_active{};
			usize                         m_done{};
			u32                           m_inflight{};
		};
	}

	Result<std::vector<Result<FileData>>> read_ring(std::span<const fs::path> files, const ReadOptions& options, Strategy label)
	{
		if (files.empty())
		{
			return std::vector<Result<FileData>>{};
		}

		UringEngine engine{ files, options, label };
		RH_CHECK_QUIET(engine.initialize());
		return engine.run();
	}

#else // no liburing at build time

	bool platform_ring_available() noexcept
	{
		return false;
	}

	Result<std::vector<Result<FileData>>> read_ring(std::span<const fs::path> files, const ReadOptions& options, Strategy)
	{
		std::vector<Result<FileData>> results{};
		results.reserve(files.size());

		for (const auto& file : files)
		{
			results.push_back(read_buffered(file, options));
		}

		return results;
	}

#endif // RHAPSODY_HAVE_LIBURING
}

#endif // !_WIN32
