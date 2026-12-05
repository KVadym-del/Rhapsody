#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000C
#endif

#include <windows.h>
#include <ioringapi.h>

#if NTDDI_VERSION < 0x0A00000B
#error "FastIO: compile Windows.cpp with NTDDI_VERSION >= NTDDI_WIN10_CO (0x0A00000B)"
#endif

#include "Detail.hpp"
#include "Log.hpp"

#include <cstring>
#include <deque>
#include <limits>

namespace Rhapsody::FastIO::Detail
{
	namespace
	{
		namespace fs = std::filesystem;

		using Log::Category;

		constexpr u64   MAX_IO_SIZE{ 1ull << 30 };
		constexpr usize MAX_BUFFER_SIZE{ std::numeric_limits<usize>::max() / 2 };

		[[nodiscard]] std::error_code win32_code(DWORD error) noexcept
		{
			return { static_cast<i32>(error), std::system_category() };
		}

		[[nodiscard]] std::error_code last_error() noexcept
		{
			return win32_code(::GetLastError());
		}

		[[nodiscard]] std::error_code hresult_code(HRESULT result) noexcept
		{
			if (HRESULT_FACILITY(result) == FACILITY_WIN32)
			{
				return win32_code(HRESULT_CODE(result));
			}

			return { static_cast<i32>(result), std::system_category() };
		}

		class Handle
		{
		public:
			Handle() noexcept = default;

			explicit Handle(HANDLE handle) noexcept
				: m_handle{ handle }
			{}

			Handle(const Handle&) = delete;
			Handle& operator=(const Handle&) = delete;

			Handle(Handle&& other) noexcept
				: m_handle{ std::exchange(other.m_handle, INVALID_HANDLE_VALUE) }
			{}

			Handle& operator=(Handle&& other) noexcept
			{
				if (this != &other)
				{
					reset(std::exchange(other.m_handle, INVALID_HANDLE_VALUE));
				}

				return *this;
			}

			~Handle()
			{
				reset();
			}

			[[nodiscard]] HANDLE get() const noexcept { return m_handle; }
			[[nodiscard]] bool   valid() const noexcept { return m_handle != INVALID_HANDLE_VALUE && m_handle != nullptr; }

			[[nodiscard]] HANDLE release() noexcept
			{
				return std::exchange(m_handle, INVALID_HANDLE_VALUE);
			}

			void reset(HANDLE handle = INVALID_HANDLE_VALUE) noexcept
			{
				if (valid())
				{
					::CloseHandle(m_handle);
				}

				m_handle = handle;
			}

		private:
			HANDLE m_handle{ INVALID_HANDLE_VALUE };
		};

		[[nodiscard]] HANDLE open_file(const fs::path& path, DWORD flags) noexcept
		{
			return ::CreateFileW(
				path.c_str(),
				GENERIC_READ,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				nullptr,
				OPEN_EXISTING,
				FILE_ATTRIBUTE_NORMAL | flags,
				nullptr
			);
		}

		[[nodiscard]] bool file_size(HANDLE handle, u64& size) noexcept
		{
			LARGE_INTEGER value{};

			if (!::GetFileSizeEx(handle, &value))
			{
				return false;
			}

			size = static_cast<u64>(value.QuadPart);
			return true;
		}

		[[nodiscard]] u64 attribute_size(const WIN32_FILE_ATTRIBUTE_DATA& attributes) noexcept
		{
			return (static_cast<u64>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
		}

		[[nodiscard]] Result<FileData> read_known(HANDLE handle, const fs::path& path, u64 size, usize chunk, Strategy label)
		{
			if (size > MAX_BUFFER_SIZE)
			{
				return io_error(win32_code(ERROR_FILE_TOO_LARGE), "read", path);
			}

			const u64 step{ chunk ? std::min<u64>(chunk, MAX_IO_SIZE) : MAX_IO_SIZE };

			AlignedBuffer buffer{ alloc_aligned(static_cast<usize>(size), 64) };

			if (!buffer)
			{
				return io_error(out_of_memory(), "allocate a buffer for", path);
			}

			u64 done{};

			while (done < size)
			{
				const DWORD want{ static_cast<DWORD>(std::min(size - done, step)) };
				DWORD       got{};

				if (!::ReadFile(handle, buffer.get() + done, want, &got, nullptr))
				{
					return io_error(last_error(), "read", path);
				}

				if (got == 0)
				{
					break; // file shrank
				}

				done += got;
			}

			return Make::heap(std::move(buffer), static_cast<usize>(done), label, false);
		}

		[[nodiscard]] Result<FileData> read_until_eof(HANDLE handle, const fs::path& path, Strategy label)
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

				const DWORD want{ static_cast<DWORD>(std::min<u64>(capacity - length, MAX_IO_SIZE)) };
				DWORD       got{};

				if (!::ReadFile(handle, buffer.get() + length, want, &got, nullptr))
				{
					const DWORD error{ ::GetLastError() };

					if (error == ERROR_BROKEN_PIPE)
					{
						break; // pipe writer closed
					}

					return io_error(win32_code(error), "read", path);
				}

				if (got == 0)
				{
					break;
				}

				length += got;
			}

			return Make::heap(std::move(buffer), length, label, false);
		}

		[[nodiscard]] Result<FileData> map_file(HANDLE handle, const fs::path& path, u64 size, Access access)
		{
			if (size > std::numeric_limits<usize>::max())
			{
				return io_error(win32_code(ERROR_FILE_TOO_LARGE), "map", path, ErrorCode::FILE_MAP_FAILED);
			}

			const Handle mapping{ ::CreateFileMappingW(handle, nullptr, PAGE_WRITECOPY, 0, 0, nullptr) };

			if (!mapping.valid())
			{
				return io_error(last_error(), "create a file mapping for", path, ErrorCode::FILE_MAP_FAILED);
			}

			void* view{ ::MapViewOfFile(mapping.get(), FILE_MAP_COPY, 0, 0, 0) };

			if (!view)
			{
				return io_error(last_error(), "map", path, ErrorCode::FILE_MAP_FAILED);
			}

			if (access == Access::Reuse)
			{
				WIN32_MEMORY_RANGE_ENTRY range{ view, static_cast<SIZE_T>(size) };
				::PrefetchVirtualMemory(::GetCurrentProcess(), 1, &range, 0);
			}

			return Make::mapped(static_cast<std::byte*>(view), static_cast<usize>(size), static_cast<usize>(size), Strategy::Mapped);
		}

		[[nodiscard]] Result<FileData> read_buffered(const fs::path& path, const ReadOptions& options)
		{
			const Handle handle{ open_file(path, FILE_FLAG_SEQUENTIAL_SCAN) };

			if (!handle.valid())
			{
				return io_error(last_error(), "open", path);
			}

			u64 size{};

			if (::GetFileType(handle.get()) != FILE_TYPE_DISK || !file_size(handle.get(), size) || size == 0)
			{
				return read_until_eof(handle.get(), path, Strategy::Small);
			}

			if (size <= options.small_max)
			{
				return read_known(handle.get(), path, size, 0, Strategy::Small);
			}

			return read_known(handle.get(), path, size, options.chunk_size, Strategy::Medium);
		}

		struct IoRingApi
		{
			decltype(&::QueryIoRingCapabilities) query{};
			decltype(&::CreateIoRing)            create{};
			decltype(&::BuildIoRingReadFile)     build_read{};
			decltype(&::SubmitIoRing)            submit{};
			decltype(&::PopIoRingCompletion)     pop{};
			decltype(&::CloseIoRing)             close{};
			bool                                 available{ false };
		};

		template <typename Function>
		void load(HMODULE module, const char* name, Function& function) noexcept
		{
			function = reinterpret_cast<Function>(reinterpret_cast<void (*)()>(::GetProcAddress(module, name)));
		}

		[[nodiscard]] const IoRingApi& io_ring() noexcept
		{
			static const IoRingApi api{ []
			{
				IoRingApi result{};

				const HMODULE module{ ::GetModuleHandleW(L"kernelbase.dll") };

				if (!module)
				{
					return result;
				}

				load(module, "QueryIoRingCapabilities", result.query);
				load(module, "CreateIoRing", result.create);
				load(module, "BuildIoRingReadFile", result.build_read);
				load(module, "SubmitIoRing", result.submit);
				load(module, "PopIoRingCompletion", result.pop);
				load(module, "CloseIoRing", result.close);

				if (!result.query || !result.create || !result.build_read || !result.submit || !result.pop || !result.close)
				{
					return result;
				}

				IORING_CAPABILITIES capabilities{};

				if (FAILED(result.query(&capabilities)) || capabilities.MaxVersion < IORING_VERSION_1)
				{
					return result;
				}

				HIORING ring{};

				if (FAILED(result.create(IORING_VERSION_1, IORING_CREATE_FLAGS{}, 8, 16, &ring)))
				{
					return result;
				}

				result.close(ring);
				result.available = true;
				return result;
			}() };

			return api;
		}

		class IoRingEngine
		{
		public:
			IoRingEngine(std::span<const fs::path> paths, const ReadOptions& options, Strategy label)
				: m_api{ io_ring() }
				, m_paths{ paths }
				, m_options{ options }
				, m_label{ label }
				, m_depth{ ring_depth(options) }
				, m_files(paths.size())
				, m_results(paths.size())
			{}

			~IoRingEngine()
			{
				if (m_ring)
				{
					drain();
				}

				for (auto& file : m_files)
				{
					file.handle.reset();
				}

				if (m_ring)
				{
					m_api.close(m_ring);
				}
			}

			IoRingEngine(const IoRingEngine&) = delete;
			IoRingEngine& operator=(const IoRingEngine&) = delete;

			[[nodiscard]] Status initialize()
			{
				const HRESULT result{ m_api.create(IORING_VERSION_1, IORING_CREATE_FLAGS{}, m_depth, m_depth * 2, &m_ring) };

				if (FAILED(result))
				{
					m_ring = nullptr;
					return make_error_fmt(ErrorCode::IO_RING_FAILED, hresult_code(result), "CreateIoRing failed (depth {})", m_depth);
				}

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
					const usize before{ m_done };

					RH_CHECK_QUIET(fill());

					if (m_inflight == 0)
					{
						if (m_done == before)
						{
							return make_error(ErrorCode::IO_RING_FAILED, "IoRing pipeline stalled");
						}

						continue;
					}

					UINT32        submitted{};
					const HRESULT result{ m_api.submit(m_ring, 1, INFINITE, &submitted) };

					if (FAILED(result))
					{
						return make_error(ErrorCode::IO_RING_FAILED, hresult_code(result), "SubmitIoRing failed");
					}

					m_unsubmitted = 0;
					reap();
				}

				return std::move(m_results);
			}

		private:
			struct Op
			{
				u32 file{};
				u64 offset{};
				u32 length{};
			};

			struct File : ChunkFile
			{
				Handle handle{};
			};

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

						RH_CHECK_QUIET(submit_read({ index, file.next_offset, length }));
						file.next_offset += length;
						++file.pending;
						continue;
					}

					if (m_next_new < m_files.size() && m_active < m_depth)
					{
						if (m_unsubmitted >= 16)
						{
							flush();
						}

						start(static_cast<u32>(m_next_new++));
						continue;
					}

					break;
				}

				return success();
			}

			void flush() noexcept
			{
				UINT32 submitted{};

				if (SUCCEEDED(m_api.submit(m_ring, 0, 0, &submitted)))
				{
					m_unsubmitted = 0;
				}
			}

			void start(u32 index)
			{
				File&           file{ m_files[index] };
				const fs::path& path{ m_paths[index] };

				++m_active;

				WIN32_FILE_ATTRIBUTE_DATA attributes{};

				if (!::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes))
				{
					file.fail(last_error(), "open");
					return finish(index);
				}

				if (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				{
					file.fail(std::make_error_code(std::errc::is_a_directory), "read");
					return finish(index);
				}

				file.direct = want_direct(m_options, m_label, attribute_size(attributes));

				constexpr DWORD ASYNC{ FILE_FLAG_OVERLAPPED };

				file.handle.reset(open_file(path, ASYNC | (file.direct ? FILE_FLAG_NO_BUFFERING : FILE_FLAG_SEQUENTIAL_SCAN)));

				if (!file.handle.valid() && file.direct && ::GetLastError() == ERROR_INVALID_PARAMETER)
				{
					file.direct = false; // volume refused unbuffered I/O
					file.handle.reset(open_file(path, ASYNC | FILE_FLAG_SEQUENTIAL_SCAN));
				}

				if (!file.handle.valid())
				{
					file.fail(last_error(), "open");
					return finish(index);
				}

				if (::GetFileType(file.handle.get()) != FILE_TYPE_DISK || !file_size(file.handle.get(), file.size) || file.size == 0 ||
					file.size > MAX_BUFFER_SIZE)
				{
					file.sync_fallback = true;
					return finish(index);
				}

				if (file.direct)
				{
					FILE_STORAGE_INFO storage{};

					if (::GetFileInformationByHandleEx(file.handle.get(), FileStorageInfo, &storage, sizeof(storage)))
					{
						file.alignment = std::max<usize>({ 4096u, storage.LogicalBytesPerSector, storage.PhysicalBytesPerSectorForPerformance });
					}
				}

				file.limit = file.direct ? round_up(file.size, file.alignment) : file.size;
				file.valid_end = file.size;
				file.buffer.reset(alloc_aligned(static_cast<usize>(file.limit), file.direct ? file.alignment : 64));

				if (!file.buffer)
				{
					file.fail(out_of_memory(), "allocate a buffer for");
					return finish(index);
				}

				m_reading.push_back(index);
			}

			[[nodiscard]] Status submit_read(const Op& op)
			{
				File&     file{ m_files[op.file] };
				const u32 slot{ m_free.back() };

				const auto build{ [&]
				{
					return m_api.build_read(
						m_ring,
						IoRingHandleRefFromHandle(file.handle.get()),
						IoRingBufferRefFromPointer(file.buffer.get() + op.offset),
						op.length,
						op.offset,
						static_cast<UINT_PTR>(slot),
						IOSQE_FLAGS_NONE
					);
				} };

				HRESULT result{ build() };

				if (FAILED(result))
				{
					flush();
					result = build();

					if (FAILED(result))
					{
						return make_error(ErrorCode::IO_RING_FAILED, hresult_code(result), "BuildIoRingReadFile failed");
					}
				}

				m_free.pop_back();
				m_ops[slot] = op;
				++m_inflight;
				++m_unsubmitted;
				return success();
			}

			void reap()
			{
				IORING_CQE completion{};

				while (m_api.pop(m_ring, &completion) == S_OK)
				{
					handle(completion);
				}
			}

			void handle(const IORING_CQE& completion)
			{
				const auto slot{ static_cast<u32>(completion.UserData) };
				const Op   op{ m_ops[slot] };

				m_free.push_back(slot);
				--m_inflight;

				File& file{ m_files[op.file] };
				u64   got{ completion.Information };

				if (FAILED(completion.ResultCode))
				{
					if (completion.ResultCode == HRESULT_FROM_WIN32(ERROR_HANDLE_EOF))
					{
						got = 0;
					}
					else
					{
						--file.pending;

						if (file.direct && completion.ResultCode == HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER))
						{
							file.sync_fallback = true; // alignment refused: redo buffered
						}
						else
						{
							file.fail(hresult_code(completion.ResultCode), "read");
						}

						file.stop();
						return maybe_finish(op.file);
					}
				}

				if (const Resubmit resubmit{ on_read_bytes(file, op.offset, op.length, got) }; resubmit.needed)
				{
					m_retry.push_back({ op.file, resubmit.offset, resubmit.length });
					return;
				}

				--file.pending;
				maybe_finish(op.file);
			}

			void maybe_finish(u32 index)
			{
				const File& file{ m_files[index] };

				if (file.pending == 0 && file.all_submitted())
				{
					finish(index);
				}
			}

			void finish(u32 index)
			{
				File& file{ m_files[index] };

				file.handle.reset();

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
					UINT32 submitted{};

					if (FAILED(m_api.submit(m_ring, 1, INFINITE, &submitted)))
					{
						break;
					}

					IORING_CQE completion{};

					while (m_inflight > 0 && m_api.pop(m_ring, &completion) == S_OK)
					{
						--m_inflight;
					}
				}
			}

			const IoRingApi&              m_api;
			std::span<const fs::path>     m_paths;
			const ReadOptions&            m_options;
			Strategy                      m_label;
			u32                           m_depth;
			HIORING                       m_ring{};
			std::vector<File>             m_files;
			std::vector<Result<FileData>> m_results;
			std::vector<Op>               m_ops{};
			std::vector<u32>              m_free{};
			std::deque<u32>               m_reading{};
			std::deque<Op>                m_retry{};
			usize                         m_next_new{};
			usize                         m_active{};
			usize                         m_done{};
			u32                           m_inflight{};
			u32                           m_unsubmitted{};
		};
	}

	// ---- writing ------------------------------------------------------------------------------
	namespace
	{
		[[nodiscard]] Status write_all(HANDLE handle, std::span<const std::byte> bytes, const fs::path& path)
		{
			if (bytes.size() >= PREALLOCATE_MIN)
			{
				FILE_ALLOCATION_INFO allocation{};
				allocation.AllocationSize.QuadPart = static_cast<LONGLONG>(bytes.size());
				::SetFileInformationByHandle(handle, FileAllocationInfo, &allocation, sizeof(allocation));
			}

			usize done{};

			while (done < bytes.size())
			{
				const DWORD want{ static_cast<DWORD>(std::min<u64>(bytes.size() - done, MAX_IO_SIZE)) };
				DWORD       written{};

				if (!::WriteFile(handle, bytes.data() + done, want, &written, nullptr))
				{
					return io_error(last_error(), "write", path, ErrorCode::FILE_WRITE_FAILED);
				}

				if (written == 0)
				{
					return io_error(win32_code(ERROR_WRITE_FAULT), "write", path, ErrorCode::FILE_WRITE_FAILED);
				}

				done += written;
			}

			return success();
		}

		[[nodiscard]] Status flush_if_durable(HANDLE handle, const fs::path& path, const WriteOptions& options)
		{
			if (options.durable && !::FlushFileBuffers(handle))
			{
				return io_error(last_error(), "flush", path, ErrorCode::FILE_WRITE_FAILED);
			}

			return success();
		}

		[[nodiscard]] bool is_transient(DWORD error) noexcept
		{
			return error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION;
		}

		[[nodiscard]] Status rename_over(HANDLE handle, const fs::path& target)
		{
			std::error_code error{};
			const fs::path  absolute{ fs::absolute(target, error) };

			if (error)
			{
				return io_error(error, "resolve", target, ErrorCode::FILE_WRITE_FAILED);
			}

			const std::wstring& name{ absolute.native() };
			const usize         name_bytes{ name.size() * sizeof(wchar_t) };

			std::vector<std::byte> storage(sizeof(FILE_RENAME_INFO) + name_bytes);
			auto*                  info{ reinterpret_cast<FILE_RENAME_INFO*>(storage.data()) };

			info->RootDirectory = nullptr;
			info->FileNameLength = static_cast<DWORD>(name_bytes);
			std::memcpy(info->FileName, name.data(), name_bytes);

			const auto size{ static_cast<DWORD>(storage.size()) };

			info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;

			if (::SetFileInformationByHandle(handle, FileRenameInfoEx, info, size))
			{
				return success();
			}

			DWORD last{ ::GetLastError() };

			if (last != ERROR_INVALID_PARAMETER && last != ERROR_NOT_SUPPORTED && last != ERROR_INVALID_FUNCTION && !is_transient(last))
			{
				return io_error(win32_code(last), "replace", target, ErrorCode::FILE_WRITE_FAILED);
			}

			info->Flags = 0;
			info->ReplaceIfExists = TRUE;

			for (u32 attempt{}; attempt < 6; ++attempt)
			{
				if (::SetFileInformationByHandle(handle, FileRenameInfo, info, size))
				{
					return success();
				}

				last = ::GetLastError();

				if (!is_transient(last))
				{
					break;
				}

				::Sleep(1u << attempt);
			}

			return io_error(win32_code(last), "replace", target, ErrorCode::FILE_WRITE_FAILED);
		}

		void delete_on_close(HANDLE handle) noexcept
		{
			FILE_DISPOSITION_INFO disposition{};
			disposition.DeleteFile = TRUE;
			::SetFileInformationByHandle(handle, FileDispositionInfo, &disposition, sizeof(disposition));
		}
	}

	Status write_file(const fs::path& path, std::span<const std::byte> bytes, const WriteOptions& options)
	{
		const Handle handle{
			::CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)
		};

		if (!handle.valid())
		{
			return io_error(last_error(), "create", path, ErrorCode::FILE_WRITE_FAILED);
		}

		RH_CHECK_QUIET(write_all(handle.get(), bytes, path));
		return flush_if_durable(handle.get(), path, options);
	}

	Status replace_file(const fs::path& path, std::span<const std::byte> bytes, const WriteOptions& options)
	{
		const fs::path temporary{ temporary_path(path) };

		const Handle handle{
			::CreateFileW(temporary.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)
		};

		if (!handle.valid())
		{
			return io_error(last_error(), "create", temporary, ErrorCode::FILE_WRITE_FAILED);
		}

		Status status{ write_all(handle.get(), bytes, temporary) };

		if (status)
		{
			status = flush_if_durable(handle.get(), temporary, options);
		}

		if (status)
		{
			status = rename_over(handle.get(), path);
		}

		if (!status)
		{
			delete_on_close(handle.get());
		}

		return status;
	}

	// ---- positional files (FileReader / FileWriter) ---------------------------------------------
	namespace
	{
		[[nodiscard]] HANDLE to_handle(NativeFile file) noexcept
		{
			return reinterpret_cast<HANDLE>(file);
		}

		[[nodiscard]] NativeFile to_native(HANDLE handle) noexcept
		{
			return reinterpret_cast<NativeFile>(handle);
		}

		[[nodiscard]] OVERLAPPED at(u64 position, HANDLE event = nullptr) noexcept
		{
			OVERLAPPED overlapped{};
			overlapped.Offset = static_cast<DWORD>(position);
			overlapped.OffsetHigh = static_cast<DWORD>(position >> 32);
			overlapped.hEvent = event;
			return overlapped;
		}

		[[nodiscard]] HANDLE thread_event() noexcept
		{
			struct Event
			{
				HANDLE handle{ ::CreateEventW(nullptr, TRUE, FALSE, nullptr) };

				~Event()
				{
					if (handle)
					{
						::CloseHandle(handle);
					}
				}
			};

			thread_local const Event event{};
			return event.handle;
		}

		[[nodiscard]] std::unexpected<Error> read_error(DWORD error, const fs::path& path)
		{
			return io_error(win32_code(error), error == ERROR_HANDLE_EOF ? "read past the end of" : "read", path);
		}
	}

	Result<NativeFile> open_reader(const fs::path& path, Access access, u64& size)
	{
		const DWORD hint{
			access == Access::Random       ? DWORD{ FILE_FLAG_RANDOM_ACCESS }
			: access == Access::Sequential ? DWORD{ FILE_FLAG_SEQUENTIAL_SCAN }
										   : DWORD{ 0 }
		};

		Handle handle{ open_file(path, FILE_FLAG_OVERLAPPED | hint) };

		if (!handle.valid())
		{
			return io_error(last_error(), "open", path);
		}

		if (::GetFileType(handle.get()) != FILE_TYPE_DISK)
		{
			return io_error(win32_code(ERROR_NOT_SUPPORTED), "read at an offset in", path);
		}

		if (!file_size(handle.get(), size))
		{
			return io_error(last_error(), "query the size of", path);
		}

		return to_native(handle.release());
	}

	Status native_read_at(NativeFile file, u64 offset, std::span<std::byte> out, const fs::path& path)
	{
		const HANDLE handle{ to_handle(file) };
		const HANDLE event{ thread_event() };

		if (!event)
		{
			return io_error(last_error(), "create a read event for", path);
		}

		usize done{};

		while (done < out.size())
		{
			OVERLAPPED  overlapped{ at(offset + done, event) };
			const DWORD want{ static_cast<DWORD>(std::min<u64>(out.size() - done, MAX_IO_SIZE)) };

			if (!::ReadFile(handle, out.data() + done, want, nullptr, &overlapped))
			{
				const DWORD error{ ::GetLastError() };

				if (error != ERROR_IO_PENDING)
				{
					return read_error(error, path);
				}
			}

			DWORD got{};

			if (!::GetOverlappedResult(handle, &overlapped, &got, TRUE))
			{
				return read_error(::GetLastError(), path);
			}

			if (got == 0)
			{
				return read_error(ERROR_HANDLE_EOF, path);
			}

			done += got;
		}

		return success();
	}

	Result<NativeFile> create_temporary(const fs::path& temporary)
	{
		Handle handle{
			::CreateFileW(temporary.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)
		};

		if (!handle.valid())
		{
			return io_error(last_error(), "create", temporary, ErrorCode::FILE_WRITE_FAILED);
		}

		return to_native(handle.release());
	}

	Status native_write_at(NativeFile file, u64 offset, std::span<const std::byte> bytes, const fs::path& path)
	{
		usize done{};

		while (done < bytes.size())
		{
			OVERLAPPED  overlapped{ at(offset + done) };
			const DWORD want{ static_cast<DWORD>(std::min<u64>(bytes.size() - done, MAX_IO_SIZE)) };
			DWORD       written{};

			if (!::WriteFile(to_handle(file), bytes.data() + done, want, &written, &overlapped))
			{
				return io_error(last_error(), "write", path, ErrorCode::FILE_WRITE_FAILED);
			}

			if (written == 0)
			{
				return io_error(win32_code(ERROR_WRITE_FAULT), "write", path, ErrorCode::FILE_WRITE_FAILED);
			}

			done += written;
		}

		return success();
	}

	Status commit_temporary(NativeFile file, const fs::path& temporary, const fs::path& target, const WriteOptions& options)
	{
		const Handle handle{ to_handle(file) };

		Status status{ flush_if_durable(handle.get(), temporary, options) };

		if (status)
		{
			status = rename_over(handle.get(), target);
		}

		if (!status)
		{
			delete_on_close(handle.get());
		}

		return status;
	}

	void discard_temporary(NativeFile file, const fs::path&) noexcept
	{
		const Handle handle{ to_handle(file) };
		delete_on_close(handle.get());
	}

	void close_file(NativeFile file) noexcept
	{
		const Handle handle{ to_handle(file) };
	}

	void unmap(std::byte* pointer, usize) noexcept
	{
		if (pointer)
		{
			::UnmapViewOfFile(pointer);
		}
	}

	bool platform_ring_available() noexcept
	{
		return io_ring().available;
	}

	Result<std::vector<Result<FileData>>> read_ring(std::span<const fs::path> files, const ReadOptions& options, Strategy label)
	{
		if (files.empty())
		{
			return std::vector<Result<FileData>>{};
		}

		IoRingEngine engine{ files, options, label };
		RH_CHECK_QUIET(engine.initialize());
		return engine.run();
	}

	Result<FileData> read_single(const fs::path& path, const ReadOptions& options)
	{
		WIN32_FILE_ATTRIBUTE_DATA attributes{};

		if (!::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes))
		{
			return io_error(last_error(), "open", path);
		}

		if (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		{
			return io_error(std::make_error_code(std::errc::is_a_directory), "read", path);
		}

		const u64 size_hint{ attribute_size(attributes) };
		Strategy  strategy{ size_hint == 0 ? Strategy::Small : choose(size_hint, options) };

		if (strategy == Strategy::Huge || strategy == Strategy::Batch)
		{
			if (ring_available())
			{
				auto results{ read_ring(std::span<const fs::path>{ &path, 1 }, options, Strategy::Huge) };

				if (results)
				{
					return std::move(results->front());
				}

				RH_LOG_WARN(Category::Core, "FastIO ring read failed, falling back to buffered I/O: {}", results.error());
			}

			strategy = Strategy::Medium;
		}

		const DWORD hint{
			strategy != Strategy::Mapped       ? DWORD{ FILE_FLAG_SEQUENTIAL_SCAN }
			: options.access == Access::Random ? DWORD{ FILE_FLAG_RANDOM_ACCESS }
											   : DWORD{ 0 }
		};

		const Handle handle{ open_file(path, hint) };

		if (!handle.valid())
		{
			return io_error(last_error(), "open", path);
		}

		u64 size{};

		if (::GetFileType(handle.get()) != FILE_TYPE_DISK || !file_size(handle.get(), size) || size == 0)
		{
			return read_until_eof(handle.get(), path, Strategy::Small);
		}

		switch (strategy)
		{
			case Strategy::Small:  return read_known(handle.get(), path, size, 0, Strategy::Small);
			case Strategy::Mapped: return map_file(handle.get(), path, size, options.access);
			default:               return read_known(handle.get(), path, size, options.chunk_size, Strategy::Medium);
		}
	}
}

#endif // _WIN32
