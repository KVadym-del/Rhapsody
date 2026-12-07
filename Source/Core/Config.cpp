#include "Config.hpp"

#include "../Core/Log.hpp"
#include "../Core/FastIO.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

#include <glaze/toml.hpp>

namespace Rhapsody::Config::Detail
{
	template <typename S, typename V, V Min, V Max>
	inline constexpr auto in_range{ [](const S&, V value) { return value >= Min && value <= Max; } };
}

template <>
struct glz::meta<Rhapsody::Config::GraphicsApi>
{
	using enum Rhapsody::Config::GraphicsApi;
	static constexpr auto value{ enumerate(D3D11, D3D12, Vulkan) };
};

template <>
struct glz::meta<Rhapsody::Config::DisplaySettings>
{
	using T = Rhapsody::Config::DisplaySettings;

	static constexpr auto extent{ Rhapsody::Config::Detail::in_range<T, Rhapsody::u32, 1u, 16384u> };

	static constexpr auto modify{
		glz::object(
			"width",  read_constraint<&T::width, extent, "display.width must be within 1..16384">,
			"height", read_constraint<&T::height, extent, "display.height must be within 1..16384">
		)
	};
};

template <>
struct glz::meta<Rhapsody::Config::RendererSettings>
{
	using T = Rhapsody::Config::RendererSettings;

	static constexpr auto frames{ Rhapsody::Config::Detail::in_range<T, Rhapsody::u32, 1u, 4u> };
	static constexpr auto samples{ [](const T&, Rhapsody::u32 value) { return value == 2 || value == 4 || value == 8; } };

	static constexpr auto modify{
		glz::object(
			"frames_in_flight", read_constraint<&T::frames_in_flight, frames, "renderer.frames_in_flight must be within 1..4">,
			"msaa_samples",     read_constraint<&T::msaa_samples, samples, "renderer.msaa_samples must be 2, 4 or 8">
		)
	};
};

template <>
struct glz::meta<Rhapsody::Config::InputSettings>
{
	using T = Rhapsody::Config::InputSettings;

	static constexpr auto positive{ [](const T&, Rhapsody::f32 value) { return std::isfinite(value) && value > 0.0f; } };

	static constexpr auto modify{
		glz::object(
			"mouse_sensitivity", read_constraint<&T::mouse_sensitivity, positive, "input.mouse_sensitivity must be > 0">
		)
	};
};


namespace Rhapsody::Config
{
	namespace
	{
		namespace fs = std::filesystem;

		using Log::Category;

		constexpr glz::opts TOML_OPTIONS{ .format = glz::TOML, .error_on_unknown_keys = false };

		class GlazeErrorCategory final : public std::error_category
		{
		public:
			constexpr GlazeErrorCategory() noexcept = default;

			[[nodiscard]] const char* name() const noexcept override
			{
				return "glaze";
			}

			[[nodiscard]] std::string message(int value) const override
			{
				return glz::format_error(static_cast<glz::error_code>(value));
			}
		};

		constinit const GlazeErrorCategory g_glaze_category{};

		[[nodiscard]] bool replace_blocked_by_open_handle([[maybe_unused]] const Error& error) noexcept
		{
#if defined(_WIN32)
			constexpr int WIN32_ERROR_ACCESS_DENIED{ 5 };
			constexpr int WIN32_ERROR_SHARING_VIOLATION{ 32 };

			const std::error_code cause{ error.cause() };
			return cause.category() == std::system_category()
				&& (cause.value() == WIN32_ERROR_ACCESS_DENIED || cause.value() == WIN32_ERROR_SHARING_VIOLATION);
#else
			return false;
#endif
		}

		[[nodiscard]] std::error_code to_error_code(glz::error_code code) noexcept
		{
			return { static_cast<i32>(code), g_glaze_category };
		}

		[[nodiscard]] std::unexpected<Error> glaze_error(
			const glz::error_ctx& context,
			std::string_view      text,
			std::string_view      source,
			std::source_location  location = std::source_location::current()
		)
		{
			const usize offset{ std::min(context.count, text.size()) };

			const usize line_start{ [&]
			{
				const usize newline{ text.rfind('\n', offset == 0 ? 0 : offset - 1) };
				return newline == std::string_view::npos ? 0 : newline + 1;
			}() };

			const usize line{ static_cast<usize>(std::count(text.begin(), text.begin() + static_cast<isize>(line_start), '\n')) + 1 };
			const usize column{ offset - line_start + 1 };

			std::string_view source_line{ text.substr(line_start) };
			source_line = source_line.substr(0, std::min(source_line.find_first_of("\r\n"), usize{ 60 }));

			const ErrorCode code{ context.ec == glz::error_code::constraint_violated ? ErrorCode::CONFIG_INVALID_VALUE
																					 : ErrorCode::CONFIG_PARSE_FAILED };

			const std::string_view detail{ context.custom_error_message };

			return make_error_fmt_at(
				location,
				code,
				to_error_code(context.ec),
				"{}:{}:{}: {}{}{} | {}",
				source,
				line,
				column,
				glz::format_error(context.ec),
				detail.empty() ? "" : ": ",
				detail,
				source_line
			);
		}

		[[nodiscard]] Status read_into(EngineConfig& config, std::string_view text, std::string_view source)
		{
			EngineConfig candidate{ config };

			if (const auto context{ glz::read<TOML_OPTIONS>(candidate, text) })
			{
				return glaze_error(context, text, source);
			}

			config = std::move(candidate);
			return success();
		}

		[[nodiscard]] Status apply_override(EngineConfig& config, std::string_view text)
		{
			const usize equals{ text.find('=') };

			if (equals == std::string_view::npos || equals == 0)
			{
				return make_error_fmt(ErrorCode::PARSE_COMMAND_LINE_ARGUMENT_FAILED, "override '{}' must look like section.key=value", text);
			}

			const std::string_view key{ text.substr(0, equals) };
			const std::string_view value{ text.substr(equals + 1) };

			const std::string as_toml{ fmt::format("{} = {}", key, value) };
			const Status      first{ read_into(config, as_toml, "command line") };

			if (first)
			{
				return first;
			}

			std::string quoted{};
			quoted.reserve(value.size() + 2);

			for (const char c : value)
			{
				if (c == '"' || c == '\\')
				{
					quoted += '\\';
				}

				quoted += c;
			}

			if (read_into(config, fmt::format("{} = \"{}\"", key, quoted), "command line"))
			{
				return success();
			}

			return first;
		}

		[[nodiscard]] Result<std::string> read_text_file(const fs::path& path)
		{
			std::ifstream file{ path, std::ios::binary };

			if (!file)
			{
				const auto cause{ errno_code() };
				return make_error_fmt(ErrorCode::LOAD_FILE_FAILED, cause, "cannot open '{}'", path.string());
			}

			std::ostringstream content{};
			content << file.rdbuf();

			if (file.bad())
			{
				const auto cause{ errno_code() };
				return make_error_fmt(ErrorCode::LOAD_FILE_FAILED, cause, "cannot read '{}'", path.string());
			}

			return std::move(content).str();
		}
	}


	Result<EngineConfig> load(const fs::path& file, std::span<const std::string_view> overrides)
	{
		EngineConfig config{};

		std::error_code ec{};

		if (fs::exists(file, ec))
		{
			RH_TRY_QUIET(const auto text, read_text_file(file));

			constexpr std::string_view UTF8_BOM{ "\xEF\xBB\xBF" };
			std::string_view           content{ text };

			if (content.starts_with(UTF8_BOM))
			{
				content.remove_prefix(UTF8_BOM.size());
			}

			if (content.find_first_not_of(" \t\r\n") == std::string_view::npos)
			{
				RH_LOG_INFO(Category::Core, "config at '{}' is empty, using defaults", file.string());
			}
			else
			{
				RH_CHECK_QUIET(read_into(config, content, file.string()));

				RH_LOG_INFO(Category::Core, "config loaded from '{}'", file.string());
			}
		}
		else
		{
			RH_LOG_INFO(Category::Core, "no config at '{}', using defaults", file.string());
		}

		for (const std::string_view text : overrides)
		{
			RH_CHECK_QUIET(apply_override(config, text));
		}

		RH_CHECK_QUIET(validate(config));

		return config;
	}

	Status save(const EngineConfig& config, const fs::path& file)
	{
		std::string text{
			"# Rhapsody engine configuration.\n"
			"# Missing keys use built-in defaults. Override any key from the command line:\n"
			"#   --set renderer.api=D3D12 --set display.vsync=true\n"
			"\n"
		};

		std::string body{};

		EngineConfig writable{ config };

		if (const auto context{ glz::write<TOML_OPTIONS>(writable, body) })
		{
			return make_error_fmt(
				ErrorCode::CONFIG_WRITE_FAILED,
				to_error_code(context.ec),
				"cannot serialise config: {}",
				glz::format_error(context)
			);
		}

		text += body;

		Status written{ FastIO::write_atomic(file, text) };

		if (!written && replace_blocked_by_open_handle(written.error()))
		{
			RH_LOG_WARN(Category::Core, "'{}' is open in another program, overwriting it in place", file.string());
			written = FastIO::write(file, text);
		}

		if (!written)
		{
			return make_error_fmt(ErrorCode::CONFIG_WRITE_FAILED, written.error().cause(), "cannot save config to '{}': {:s}", file.string(), written.error());
		}

		RH_LOG_INFO(Category::Core, "config saved to '{}'", file.string());
		return success();
	}

	Status validate([[maybe_unused]] const EngineConfig& config)
	{
#if !defined(_WIN32)
		if (config.renderer.api == GraphicsApi::D3D12)
		{
			return make_error(ErrorCode::CONFIG_INVALID_VALUE, "renderer.api = D3D12 is only available on Windows");
		}
		else if (config.renderer.api == GraphicsApi::D3D11)
		{
			return make_error(ErrorCode::CONFIG_INVALID_VALUE, "renderer.api = D3D11 is only available on Windows");
		}
#endif

		return success();
	}
}
