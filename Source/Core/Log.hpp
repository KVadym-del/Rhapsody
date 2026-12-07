#pragma once

#include "Types.hpp"
#include "Expected.hpp"

#include <array>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

#include <fmt/format.h>

#include <quill/LogMacros.h>
#include <quill/Logger.h>

template <>
struct quill::Codec<Rhapsody::Expected::Error>
{
	using Error = Rhapsody::Expected::Error;

	static_assert(std::is_trivially_copyable_v<std::source_location>);
	static_assert(std::is_trivially_copyable_v<std::error_code>);

	struct Header
	{
		Rhapsody::Expected::ErrorCode code;
		Rhapsody::u32                 message_length;
		std::source_location          location;
		std::error_code               cause;
	};

	static size_t compute_encoded_size(SizeCacheVector&, const Error& error) noexcept
	{
		return sizeof(Header) + error.message().size();
	}

	static void encode(std::byte*& buffer, const SizeCacheVector&, uint32_t&, const Error& error) noexcept
	{
		const auto   message{ error.message() };
		const Header header{ error.code, static_cast<Rhapsody::u32>(message.size()), error.location, error.cause() };

		std::memcpy(buffer, &header, sizeof(Header));
		buffer += sizeof(Header);

		std::memcpy(buffer, message.data(), message.size());
		buffer += message.size();
	}

	static std::string decode_arg(std::byte*& buffer) noexcept
	{
		Header header{};
		std::memcpy(&header, buffer, sizeof(Header));
		buffer += sizeof(Header);

		const std::string_view message{ reinterpret_cast<const char*>(buffer), header.message_length };
		buffer += header.message_length;

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
		try
#endif
		{
			Error error{ header.code, header.location };

			if (header.cause || !message.empty())
			{
				if (auto* payload{ error.payload() })
				{
					payload->cause = header.cause;
					payload->length = static_cast<Rhapsody::u32>(message.size());
					std::memcpy(payload->text, message.data(), message.size());
				}
			}

			return fmt::format("{}", error);
		}
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
		catch (...)
		{
			return std::string{ Rhapsody::Expected::to_string(header.code) };
		}
#endif
	}

	static void decode_and_store_arg(std::byte*& buffer, DynamicFormatArgStore* args_store)
	{
		args_store->push_back(decode_arg(buffer));
	}
};

namespace Rhapsody::Log
{
	using Logger = quill::Logger;
	using Level = quill::LogLevel;

	enum class Category : u8
	{
		Core = 0,
		Window,
		Renderer,
		NRI,
		Assets,
		Editor,

		COUNT
	};

	inline constexpr usize CATEGORY_COUNT{ static_cast<usize>(Category::COUNT) };

	[[nodiscard]] constexpr std::string_view category_name(Category category) noexcept
	{
		switch (category)
		{
			case Category::Core:     return "Core";
			case Category::Window:   return "Window";
			case Category::Renderer: return "Renderer";
			case Category::NRI:      return "NRI";
			case Category::Assets:   return "Assets";
			case Category::Editor:   return "Editor";
			case Category::COUNT:    break;
		}

		return "Unknown";
	}

	namespace Detail
	{
		inline std::array<Logger*, CATEGORY_COUNT> loggers{};
	}

	[[nodiscard]] inline Logger* logger(Category category) noexcept
	{
		return Detail::loggers[static_cast<usize>(category)];
	}

	struct Options
	{
		std::string log_file{ "Logs/rhapsody.log" };
		bool        console{ true };
		bool        colours{ true };

		Level default_level{ Level::Info };

		u32 max_file_size{ 32u * 1024u * 1024u };
		u32 max_backup_files{ 8 };

		u32 backtrace_capacity{ 64 };

		bool crash_handler{ true };

		std::optional<u16> backend_cpu_affinity{};

		std::string backend_thread_name{ "RhapsodyLog" };

		std::string calling_thread_name{ "Main" };
	};

	[[nodiscard]] Status init(const Options& options = {});

	void shutdown() noexcept;

	void flush() noexcept;

	void set_level(Category category, Level level) noexcept;
	void set_level_all(Level level) noexcept;

	void name_current_thread(const char* name) noexcept;

	void register_current_thread(const char* name) noexcept;
}

#define RH_DETAIL_LOG(quill_macro, category, ...)                                               \
    do                                                                                          \
    {                                                                                           \
        if (::Rhapsody::Log::Logger* rh_detail_logger_ {::Rhapsody::Log::logger(category)})     \
            [[likely]]                                                                          \
        {                                                                                       \
            quill_macro(rh_detail_logger_, __VA_ARGS__);                                        \
        }                                                                                       \
    }                                                                                           \
    while (false)

#define RH_DETAIL_LOG_N(quill_macro, n, category, ...)                                          \
    do                                                                                          \
    {                                                                                           \
        if (::Rhapsody::Log::Logger* rh_detail_logger_ {::Rhapsody::Log::logger(category)})     \
            [[likely]]                                                                          \
        {                                                                                       \
            quill_macro(n, rh_detail_logger_, __VA_ARGS__);                                     \
        }                                                                                       \
    }                                                                                           \
    while (false)

#define RH_LOG_TRACE(category, ...)    RH_DETAIL_LOG(QUILL_LOG_TRACE_L1, category, __VA_ARGS__)
#define RH_LOG_TRACE_L2(category, ...) RH_DETAIL_LOG(QUILL_LOG_TRACE_L2, category, __VA_ARGS__)
#define RH_LOG_TRACE_L3(category, ...) RH_DETAIL_LOG(QUILL_LOG_TRACE_L3, category, __VA_ARGS__)
#define RH_LOG_DEBUG(category, ...)    RH_DETAIL_LOG(QUILL_LOG_DEBUG, category, __VA_ARGS__)
#define RH_LOG_INFO(category, ...)     RH_DETAIL_LOG(QUILL_LOG_INFO, category, __VA_ARGS__)
#define RH_LOG_WARN(category, ...)     RH_DETAIL_LOG(QUILL_LOG_WARNING, category, __VA_ARGS__)
#define RH_LOG_ERROR(category, ...)    RH_DETAIL_LOG(QUILL_LOG_ERROR, category, __VA_ARGS__)
#define RH_LOG_CRITICAL(category, ...) RH_DETAIL_LOG(QUILL_LOG_CRITICAL, category, __VA_ARGS__)

#define RH_LOG_BACKTRACE(category, ...) RH_DETAIL_LOG(QUILL_LOG_BACKTRACE, category, __VA_ARGS__)

#define RH_LOG_DEBUG_EVERY(interval, category, ...) RH_DETAIL_LOG_N(QUILL_LOG_DEBUG_LIMIT, interval, category, __VA_ARGS__)
#define RH_LOG_INFO_EVERY(interval, category, ...)  RH_DETAIL_LOG_N(QUILL_LOG_INFO_LIMIT, interval, category, __VA_ARGS__)
#define RH_LOG_WARN_EVERY(interval, category, ...)  RH_DETAIL_LOG_N(QUILL_LOG_WARNING_LIMIT, interval, category, __VA_ARGS__)
#define RH_LOG_ERROR_EVERY(interval, category, ...) RH_DETAIL_LOG_N(QUILL_LOG_ERROR_LIMIT, interval, category, __VA_ARGS__)

#define RH_LOG_DEBUG_EVERY_N(n, category, ...) RH_DETAIL_LOG_N(QUILL_LOG_DEBUG_LIMIT_EVERY_N, n, category, __VA_ARGS__)
#define RH_LOG_WARN_EVERY_N(n, category, ...)  RH_DETAIL_LOG_N(QUILL_LOG_WARNING_LIMIT_EVERY_N, n, category, __VA_ARGS__)

#define RH_LOGV_DEBUG(category, ...) RH_DETAIL_LOG(QUILL_LOGV_DEBUG, category, __VA_ARGS__)
#define RH_LOGV_INFO(category, ...)  RH_DETAIL_LOG(QUILL_LOGV_INFO, category, __VA_ARGS__)

#define RH_DETAIL_CONCAT_IMPL(a, b) a##b
#define RH_DETAIL_CONCAT(a, b)      RH_DETAIL_CONCAT_IMPL(a, b)
#define RH_DETAIL_UNIQUE(base) RH_DETAIL_CONCAT(base, __COUNTER__)

#define RH_DETAIL_LOG_IF_ERROR(result, category, expr)                                          \
    do                                                                                          \
    {                                                                                           \
        auto result {(expr)};                                                                   \
        if (!result.has_value()) [[unlikely]]                                                   \
        {                                                                                       \
            RH_LOG_ERROR(category, "{}", result.error());                                       \
        }                                                                                       \
    }                                                                                           \
    while (false)

#define RH_DETAIL_CHECK(result, log_statement, expr)                                            \
    do                                                                                          \
    {                                                                                           \
        auto result {(expr)};                                                                   \
        if (!result.has_value()) [[unlikely]]                                                   \
        {                                                                                       \
            log_statement;                                                                      \
            return std::unexpected(std::move(result).error());                                  \
        }                                                                                       \
    }                                                                                           \
    while (false)

#define RH_DETAIL_TRY(result, log_statement, declaration, expr)                                 \
    auto result {(expr)};                                                                       \
    if (!result.has_value()) [[unlikely]]                                                       \
    {                                                                                           \
        log_statement;                                                                          \
        return std::unexpected(std::move(result).error());                                      \
    }                                                                                           \
    declaration {std::move(result).value()}

#define RH_DETAIL_CHECK_N(result, category, expr) \
    RH_DETAIL_CHECK(result, RH_LOG_ERROR(category, "{}", result.error()), expr)
#define RH_DETAIL_TRY_N(result, category, declaration, expr) \
    RH_DETAIL_TRY(result, RH_LOG_ERROR(category, "{}", result.error()), declaration, expr)

#define RH_LOG_IF_ERROR(category, expr) RH_DETAIL_LOG_IF_ERROR(RH_DETAIL_UNIQUE(rh_result_), category, expr)

#define RH_CHECK(category, expr)              RH_DETAIL_CHECK_N(RH_DETAIL_UNIQUE(rh_result_), category, expr)
#define RH_TRY(category, declaration, expr)   RH_DETAIL_TRY_N(RH_DETAIL_UNIQUE(rh_result_), category, declaration, expr)
#define RH_CHECK_QUIET(expr)                  RH_DETAIL_CHECK(RH_DETAIL_UNIQUE(rh_result_), (void) 0, expr)
#define RH_TRY_QUIET(declaration, expr)       RH_DETAIL_TRY(RH_DETAIL_UNIQUE(rh_result_), (void) 0, declaration, expr)


#if defined(_MSC_VER)
#define RH_DEBUG_BREAK() __debugbreak()
#elif defined(__clang__)
#define RH_DEBUG_BREAK() __builtin_debugtrap()
#elif defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#define RH_DEBUG_BREAK() __asm__ volatile("int3")
#elif defined(SIGTRAP)
#define RH_DEBUG_BREAK() std::raise(SIGTRAP)
#else
#define RH_DEBUG_BREAK() std::abort()
#endif

#define RH_FATAL(category, ...)                                                                 \
    do                                                                                          \
    {                                                                                           \
        RH_LOG_CRITICAL(category, __VA_ARGS__);                                                 \
        ::Rhapsody::Log::flush();                                                               \
        RH_DEBUG_BREAK();                                                                       \
        std::abort();                                                                           \
    }                                                                                           \
    while (false)

#if !defined(RHAPSODY_ENABLE_ASSERTS)
#if defined(NDEBUG)
#define RHAPSODY_ENABLE_ASSERTS 0
#else
#define RHAPSODY_ENABLE_ASSERTS 1
#endif
#endif

#if RHAPSODY_ENABLE_ASSERTS
#define RH_ASSERT(category, condition, ...)                                                 \
        do                                                                                      \
        {                                                                                       \
            if (!(condition)) [[unlikely]]                                                      \
            {                                                                                   \
                RH_LOG_CRITICAL(category, "Assertion failed: {}", #condition);                  \
                __VA_OPT__(RH_LOG_CRITICAL(category, __VA_ARGS__);)                             \
                ::Rhapsody::Log::flush();                                                       \
                RH_DEBUG_BREAK();                                                               \
            }                                                                                   \
        }                                                                                       \
        while (false)
#else
#define RH_ASSERT(category, condition, ...) \
        do                                      \
        {                                       \
            (void) sizeof(condition);           \
        }                                       \
        while (false)
#endif


namespace Rhapsody::Log
{
	class ScopedTimer
	{
	public:
		explicit ScopedTimer(
			Category             category,
			const char* label,
			std::source_location location = std::source_location::current()
		) noexcept
			: m_logger{ logger(category) }
			, m_label{ label }
			, m_location{ location }
		{
			if (m_logger && m_logger->should_log_statement(Level::Debug))
			{
				m_start = std::chrono::steady_clock::now();
			}
			else
			{
				m_logger = nullptr;
			}
		}

		ScopedTimer(const ScopedTimer&) = delete;
		ScopedTimer& operator=(const ScopedTimer&) = delete;

		~ScopedTimer()
		{
			if (!m_logger)
			{
				return;
			}

			const std::chrono::duration<double, std::milli> elapsed{ std::chrono::steady_clock::now() - m_start };

			QUILL_LOG_RUNTIME_METADATA_SHALLOW(
				m_logger,
				Level::Debug,
				m_location.file_name(),
				m_location.line(),
				m_location.function_name(),
				"",
				"{} took {:.3f} ms",
				m_label,
				elapsed.count()
			);
		}

	private:
		Logger* m_logger{};
		const char* m_label{};
		std::source_location                  m_location{};
		std::chrono::steady_clock::time_point m_start{};
	};
}

#if !defined(QUILL_COMPILE_ACTIVE_LOG_LEVEL) || (QUILL_COMPILE_ACTIVE_LOG_LEVEL <= QUILL_COMPILE_ACTIVE_LOG_LEVEL_DEBUG)
#define RH_SCOPED_TIMER(category, label) \
        const ::Rhapsody::Log::ScopedTimer RH_DETAIL_UNIQUE(rh_timer_) {category, label}
#else
#define RH_SCOPED_TIMER(category, label) static_cast<void>(0)
#endif