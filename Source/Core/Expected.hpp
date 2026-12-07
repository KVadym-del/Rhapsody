#pragma once

#include "Types.hpp"

#include <algorithm>
#include <cerrno>
#include <concepts>
#include <cstring>
#include <expected>
#include <memory>
#include <new>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

#include <fmt/base.h>
#include <fmt/format.h>

#if defined(_MSC_VER) && !defined(__clang__)
#define RHAPSODY_COLD __declspec(noinline)
#else
#define RHAPSODY_COLD [[gnu::cold, gnu::noinline]]
#endif

namespace Rhapsody::Expected
{
	constexpr usize MAX_ERROR_MESSAGE_LENGTH{ 256 };

#define RHAPSODY_ERROR_CODES(X)                              \
    X(NONE,                                     0)           \
                                                             \
    /* Core */                                               \
    X(LOAD_FILE_FAILED,                         100)         \
    X(FILE_NOT_FOUND,                           101)         \
    X(INVALID_ARGUMENT,                         102)         \
    X(CORRUPTED_FILE,                           103)         \
    X(PARSE_COMMAND_LINE_ARGUMENT_FAILED,       104)         \
    X(CONFIG_PARSE_FAILED,                      105)         \
    X(CONFIG_INVALID_VALUE,                     106)         \
    X(CONFIG_WRITE_FAILED,                      107)         \
    X(FILE_READ_FAILED,                         108)         \
    X(FILE_MAP_FAILED,                          109)         \
    X(FILE_IS_DIRECTORY,                        110)         \
    X(FILE_TOO_LARGE,                           111)         \
    X(OUT_OF_MEMORY,                            112)         \
    X(IO_RING_FAILED,                           113)         \
    X(FILE_WRITE_FAILED,                        114)         \
    X(USER_FOLDER_NOT_FOUND,                    115)         \
                                                             \
    /* C / C++ standard library */                           \
    X(STD_FWRITE_FAILED,                        200)         \
                                                             \
    /* Window / GLFW */                                      \
    X(GLFW_INITIALIZATION_FAILED,               300)         \
    X(GLFW_FAILED_TO_CREATE_WINDOW,             301)         \
    X(WINDOW_INIT_FAILED,                       302)         \
    X(WINDOW_CREATION_FAILED,                   303)         \
    X(INVALID_WINDOW_EXTENT,                    304)         \
    X(WINDOW_PLATFORM_UNSUPPORTED,              305)         \
                                                             \
    /* NRI — mirrors of nri::Result */                       \
    X(NRI_FAILURE,                              400)         \
    X(NRI_INVALID_ARGUMENT,                     401)         \
    X(NRI_OUT_OF_MEMORY,                        402)         \
    X(NRI_UNSUPPORTED,                          403)         \
    X(NRI_DEVICE_LOST,                          404)         \
    X(NRI_OUT_OF_DATE,                          405)         \
    X(NRI_INVALID_SDK,                          406)         \
    X(NRI_INVALID_SHADER,                       407)         \
    X(NRI_UNKNOWN,                              499)         \
                                                             \
    /* NRI — failed operations */                            \
    X(NRI_ADAPTER_ENUMERATION_FAILED,           500)         \
    X(NRI_DEVICE_CREATION_FAILED,               501)         \
    X(NRI_GET_INTERFACE_FAILED,                 502)         \
    X(NRI_SWAP_CHAIN_CREATION_FAILED,           503)         \
    X(NRI_TEXTURE_VIEW_CREATION_FAILED,         504)         \
    X(NRI_FENCE_CREATION_FAILED,                505)         \
    X(NRI_COMMAND_ALLOCATOR_CREATION_FAILED,    506)         \
    X(NRI_COMMAND_BUFFER_CREATION_FAILED,       507)         \
    X(NRI_PIPELINE_DESCRIPTOR_IS_EMPTY_FAILED,  508)         \
    X(NRI_PIPELINE_LAYOUT_CREATION_FAILED,      509)         \
    X(NRI_GRAPHICS_PIPELINE_CREATION_FAILED,    510)         \
    X(NRI_PIPELINE_CACHE_CREATION_FAILED,       511)         \
    X(NRI_DESCRIPTOR_POOL_CREATION_FAILED,      512)         \
    X(NRI_BUFFER_CREATION_FAILED,               513)         \
    X(NRI_MEMORY_ALLOCATION_FAILED,             514)         \
    X(NRI_BUFFER_VIEW_CREATION_FAILED,          515)         \
    X(NRI_DESCRIPTOR_SET_ALLOCATION_FAILED,     516)         \
    X(NRI_DATA_UPLOAD_FAILED,                   517)         \
    X(NRI_INVALID_SHADER_EXT,                   518)         \
    X(NRI_UNSUPPORTED_FEATURE,                  519)         \
    X(NRI_PIPELINE_CACHE_DATA_RETRIEVAL_FAILED, 520)         \
    X(NRI_PIPELINE_CACHE_DATA_SAVE_FAILED,      521)         \
    X(NRI_TEXTURE_CREATION_FAILED,              522)         \
    X(NRI_SAMPLER_CREATION_FAILED,              523)         \
    X(NRI_STREAMER_CREATION_FAILED,             524)         \
    X(NRI_GET_QUEUE_FAILED,                     525)         \
    X(NRI_QUERY_POOL_CREATION_FAILED,           526)         \
    X(NRI_IMGUI_CREATION_FAILED,                527)         \
                                                             \
    /* Resources */                                          \
    X(TEXTURE_LOAD_FAILED,                      600)         \
    X(SHADER_LOAD_FAILED,                       601)         \
	X(SHADER_STAGE_BIT_INVALID,                 602)		 \
    X(SCENE_LOAD_FAILED,                        603)         \
    X(SHADER_COMPILE_FAILED,                    604)         \
    X(TEXTURE_COOK_FAILED,                      605)         \
    X(MESH_IMPORT_FAILED,                       606)         \
    X(MESH_COOK_FAILED,                         607)         \
    X(MESH_LOAD_FAILED,                         608)         \
    X(ASSET_NOT_FOUND,                          609)         \
    X(ASSET_COMPRESSION_FAILED,                 610)         \
    X(ASSET_DECOMPRESSION_FAILED,               611)         \
    X(ASSET_VERSION_MISMATCH,                   612)         \
    X(ASSET_COOKING_DISABLED,                   613)         \
    X(ASSET_CACHE_WRITE_FAILED,                 614)         \
    X(PACK_OPEN_FAILED,                         615)         \
    X(PACK_WRITE_FAILED,                        616)         \
    X(PROJECT_LOAD_FAILED,                      617)         \
    X(ASSET_REGISTRY_FAILED,                    618)         \
    X(LEVEL_LOAD_FAILED,                        619)         \
    X(LEVEL_SAVE_FAILED,                        620)         \
    X(LEVEL_INVALID,                            621)         \
    X(SCENE_HIERARCHY_INVALID,                  622)         \
    X(PROJECT_CREATE_FAILED,                    623)         \
                                                             \
    /* Boost */                                              \
    X(BOOST_INTERPROCESS_ERROR,                 700)         \
                                                             \
    /* Logging */                                            \
    X(LOG_INIT_FAILED,                          800)         \
                                                             \
    /* Editor */                                             \
    X(EDITOR_INIT_FAILED,                       900)

	enum class ErrorCode : u32
	{
#define RHAPSODY_X(name, value) name = value,
		RHAPSODY_ERROR_CODES(RHAPSODY_X)
#undef RHAPSODY_X
	};

	[[nodiscard]] constexpr std::string_view to_string(ErrorCode code) noexcept
	{
		switch (code)
		{
#define RHAPSODY_X(name, value) \
    case ErrorCode::name:       \
        return #name;
			RHAPSODY_ERROR_CODES(RHAPSODY_X)
#undef RHAPSODY_X
		}

		return "UNRECOGNISED_ERROR_CODE";
	}

	[[nodiscard]] constexpr std::string_view format_as(ErrorCode code) noexcept
	{
		return to_string(code);
	}

	[[nodiscard]] constexpr u32 error_value(ErrorCode code) noexcept
	{
		return static_cast<u32>(code);
	}

	[[nodiscard]] constexpr u32 error_group(ErrorCode code) noexcept
	{
		return error_value(code) / 100;
	}

	enum class Condition : i32
	{
		DeviceLost       = 1,
		SurfaceOutOfDate = 2,
	};

	class ConditionCategory final : public std::error_category
	{
	public:
		constexpr ConditionCategory() noexcept = default;

		[[nodiscard]] const char* name() const noexcept override
		{
			return "rhapsody.condition";
		}

		[[nodiscard]] std::string message(int value) const override
		{
			switch (static_cast<Condition>(value))
			{
				case Condition::DeviceLost:       return "device lost";
				case Condition::SurfaceOutOfDate: return "surface out of date";
			}

			return "unknown condition";
		}
	};

	inline constinit const ConditionCategory g_condition_category{};

	[[nodiscard]] inline std::error_condition make_error_condition(Condition condition) noexcept
	{
		return { static_cast<i32>(condition), g_condition_category };
	}

	class ErrorCategory final : public std::error_category
	{
	public:
		ErrorCategory() noexcept = default;

		[[nodiscard]] const char* name() const noexcept override
		{
			return "rhapsody";
		}

		[[nodiscard]] std::string message(int value) const override
		{
			return std::string{ to_string(static_cast<ErrorCode>(value)) };
		}

		[[nodiscard]] std::error_condition default_error_condition(int value) const noexcept override
		{
			switch (static_cast<u32>(value))
			{
				case error_value(ErrorCode::FILE_NOT_FOUND):
				case error_value(ErrorCode::ASSET_NOT_FOUND):              return std::errc::no_such_file_or_directory;
				case error_value(ErrorCode::INVALID_ARGUMENT):
				case error_value(ErrorCode::NRI_INVALID_ARGUMENT):
				case error_value(ErrorCode::INVALID_WINDOW_EXTENT):        return std::errc::invalid_argument;
				case error_value(ErrorCode::OUT_OF_MEMORY):
				case error_value(ErrorCode::NRI_OUT_OF_MEMORY):
				case error_value(ErrorCode::NRI_MEMORY_ALLOCATION_FAILED): return std::errc::not_enough_memory;
				case error_value(ErrorCode::FILE_IS_DIRECTORY):            return std::errc::is_a_directory;
				case error_value(ErrorCode::FILE_TOO_LARGE):               return std::errc::file_too_large;
				case error_value(ErrorCode::NRI_UNSUPPORTED):
				case error_value(ErrorCode::NRI_UNSUPPORTED_FEATURE):
				case error_value(ErrorCode::WINDOW_PLATFORM_UNSUPPORTED):  return std::errc::not_supported;
				case error_value(ErrorCode::NRI_DEVICE_LOST):              return make_error_condition(Condition::DeviceLost);
				case error_value(ErrorCode::NRI_OUT_OF_DATE):              return make_error_condition(Condition::SurfaceOutOfDate);
				case error_value(ErrorCode::CORRUPTED_FILE):               return std::errc::illegal_byte_sequence;
				case error_value(ErrorCode::FILE_READ_FAILED):
				case error_value(ErrorCode::FILE_WRITE_FAILED):
				case error_value(ErrorCode::STD_FWRITE_FAILED):           return std::errc::io_error;
				default:												   return std::error_condition{ value, *this };
			}
		}
	};

	[[nodiscard]] inline const std::error_category& error_category() noexcept
	{
		static const ErrorCategory category{};
		return category;
	}

	[[nodiscard]] inline std::error_code make_error_code(ErrorCode code) noexcept
	{
		return { static_cast<i32>(code), error_category() };
	}

	[[nodiscard]] inline std::error_code errno_code() noexcept
	{
		return { errno, std::generic_category() };
	}
}

template <>
struct std::is_error_code_enum<Rhapsody::Expected::ErrorCode> : std::true_type
{};

template <>
struct std::is_error_condition_enum<Rhapsody::Expected::Condition> : std::true_type
{};

namespace Rhapsody::Expected
{
	class Error
	{
	public:
		struct Payload
		{
			std::error_code	cause{};
			u32				length{};
			char			text[MAX_ERROR_MESSAGE_LENGTH]{};
		};

		ErrorCode            code{ ErrorCode::NONE };
		std::source_location location{};

		Error() noexcept = default;

		Error(ErrorCode error_code, std::source_location source_location) noexcept
			: code{ error_code }
			, location{ source_location }
		{}

		Error(const Error& other) noexcept
			: code{ other.code }
			, location{ other.location }
			, m_payload{ clone(other.m_payload.get()) }
		{}

		Error& operator=(const Error& other) noexcept
		{
			if (this != &other)
			{
				code = other.code;
				location = other.location;
				m_payload.reset(clone(other.m_payload.get()));
			}

			return *this;
		}

		Error(Error&&) noexcept = default;
		Error& operator=(Error&&) noexcept = default;
		~Error() = default;

		[[nodiscard]] std::string_view message() const noexcept
		{
			return m_payload ? std::string_view{ m_payload->text, m_payload->length } : std::string_view{};
		}

		[[nodiscard]] std::error_code cause() const noexcept
		{
			return m_payload ? m_payload->cause : std::error_code{};
		}

		[[nodiscard]] std::error_code error_code() const noexcept
		{
			return make_error_code(code);
		}

		[[nodiscard]] u32 value() const noexcept
		{
			return error_value(code);
		}

		[[nodiscard]] bool is(const std::error_condition& condition) const noexcept
		{
			return error_code() == condition || cause() == condition;
		}

		[[nodiscard]] Payload* payload() noexcept
		{
			if (!m_payload)
			{
				m_payload.reset(new (std::nothrow) Payload{});
			}

			return m_payload.get();
		}

	private:
		[[nodiscard]] static Payload* clone(const Payload* source) noexcept
		{
			return source ? new (std::nothrow) Payload{ *source } : nullptr;
		}

		std::unique_ptr<Payload> m_payload{};
	};

	static_assert(
		sizeof(Error) <= 2 * sizeof(void*) + sizeof(std::source_location),
		"Error is embedded in every Result<T>; keep it small"
		);

	using Status = std::expected<void, Error>;

	template <typename T = void>
	using Result = std::expected<T, Error>;

	[[nodiscard]] inline Status success() noexcept
	{
		return {};
	}


	namespace Detail
	{
		inline void write_message(Error::Payload& payload, std::string_view text) noexcept
		{
			const usize length{ std::min(text.size(), MAX_ERROR_MESSAGE_LENGTH) };
			std::memcpy(payload.text, text.data(), length);
			payload.length = static_cast<u32>(length);

			if (text.size() > MAX_ERROR_MESSAGE_LENGTH)
			{
				std::memcpy(payload.text + MAX_ERROR_MESSAGE_LENGTH - 3, "...", 3);
			}
		}

		[[nodiscard]] RHAPSODY_COLD inline std::unexpected<Error> make_error_v(
			ErrorCode            code,
			std::error_code      cause,
			std::source_location location,
			fmt::string_view     format,
			fmt::format_args     args
		)
		{
			Error error{ code, location };

			if (auto* payload{ error.payload() })
			{
				payload->cause = cause;

				const auto result{ fmt::vformat_to_n(payload->text, MAX_ERROR_MESSAGE_LENGTH, format, args) };
				payload->length = static_cast<u32>(std::min(result.size, MAX_ERROR_MESSAGE_LENGTH));

				if (result.size > MAX_ERROR_MESSAGE_LENGTH)
				{
					std::memcpy(payload->text + MAX_ERROR_MESSAGE_LENGTH - 3, "...", 3);
				}
			}

			return std::unexpected(std::move(error));
		}

		template <typename... Args>
		struct FormatWithLocation
		{
			fmt::format_string<Args...> format{};
			std::source_location        location{};

			template <typename S> requires std::convertible_to<const S&, std::string_view>
			consteval FormatWithLocation(const S& string, std::source_location loc = std::source_location::current())
				: format{ string }
				, location{ loc }
			{}
		};
	}

	[[nodiscard]] RHAPSODY_COLD inline std::unexpected<Error> make_error(
		ErrorCode            code,
		std::string_view     message = {},
		std::source_location location = std::source_location::current()
	) noexcept
	{
		Error error{ code, location };

		if (!message.empty())
		{
			if (auto* payload{ error.payload() })
			{
				Detail::write_message(*payload, message);
			}
		}

		return std::unexpected(std::move(error));
	}

	[[nodiscard]] RHAPSODY_COLD inline std::unexpected<Error> make_error(
		ErrorCode            code,
		std::error_code      cause,
		std::string_view     message = {},
		std::source_location location = std::source_location::current()
	) noexcept
	{
		Error error{ code, location };

		if (auto* payload{ error.payload() })
		{
			payload->cause = cause;
			Detail::write_message(*payload, message);
		}

		return std::unexpected(std::move(error));
	}

	[[nodiscard]] inline std::unexpected<Error> make_error(Error error) noexcept
	{
		return std::unexpected(std::move(error));
	}

	template <typename... Args>
	[[nodiscard]] std::unexpected<Error> make_error_fmt(
		ErrorCode                                                 code,
		Detail::FormatWithLocation<std::type_identity_t<Args>...> format,
		Args&&... args
	)
	{
		return Detail::make_error_v(code, {}, format.location, format.format.get(), fmt::make_format_args(args...));
	}

	template <typename... Args>
	[[nodiscard]] std::unexpected<Error> make_error_fmt(
		ErrorCode                                                 code,
		std::error_code                                           cause,
		Detail::FormatWithLocation<std::type_identity_t<Args>...> format,
		Args&&... args
	)
	{
		return Detail::make_error_v(code, cause, format.location, format.format.get(), fmt::make_format_args(args...));
	}

	template <typename... Args>
	[[nodiscard]] std::unexpected<Error> make_error_fmt_at(
		std::source_location        location,
		ErrorCode                   code,
		fmt::format_string<Args...> format,
		Args&&... args
	)
	{
		return Detail::make_error_v(code, {}, location, format.get(), fmt::make_format_args(args...));
	}

	template <typename... Args>
	[[nodiscard]] std::unexpected<Error> make_error_fmt_at(
		std::source_location        location,
		ErrorCode                   code,
		std::error_code             cause,
		fmt::format_string<Args...> format,
		Args&&... args
	)
	{
		return Detail::make_error_v(code, cause, location, format.get(), fmt::make_format_args(args...));
	}

	[[nodiscard]] std::string to_string(const Error& error);
}


template <>
struct fmt::formatter<Rhapsody::Expected::Error>
{
	bool short_form{ false };

	constexpr auto parse(fmt::format_parse_context& context)
	{
		auto it{ context.begin() };

		if (it != context.end() && *it == 's')
		{
			short_form = true;
			++it;
		}

		if (it != context.end() && *it != '}')
		{
			fmt::report_error("invalid format spec for Rhapsody::Error, expected {} or {:s}");
		}

		return it;
	}

	template <typename Context>
	auto format(const Rhapsody::Expected::Error& error, Context& context) const
	{
		auto out{ context.out() };

		const auto message{ error.message() };
		out = fmt::format_to(out, "{}{}[{}={}]", message, message.empty() ? "" : " ", error.code, error.value());

		if (short_form)
		{
			return out;
		}

		if (const auto cause{ error.cause() })
		{
			out = fmt::format_to(out, " (cause: {}:{} {})", cause.category().name(), cause.value(), cause.message());
		}

		return fmt::format_to(
			out,
			" at {}:{} in {}",
			error.location.file_name(),
			error.location.line(),
			error.location.function_name()
		);
	}
};

namespace Rhapsody::Expected
{
	[[nodiscard]] inline std::string to_string(const Error& error)
	{
		return fmt::format("{}", error);
	}
}

namespace Rhapsody
{
	using namespace Expected;
}