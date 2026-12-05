#include "Log.hpp"

#include <quill/Backend.h>
#include <quill/Frontend.h>
#include <quill/sinks/ConsoleSink.h>
#include <quill/sinks/RotatingFileSink.h>

#include <atomic>
#include <cstdio>
#include <exception>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__) || defined(__APPLE__)
#include <pthread.h>
#endif

namespace Rhapsody::Log
{
	namespace
	{
		constexpr const char* CONSOLE_PATTERN{
			"%(time) %(log_level_short_code) %(logger:<10) %(short_source_location:<30) %(message)"
		};

		constexpr const char* FILE_PATTERN{
			"%(time) [%(thread_id):%(thread_name)] %(log_level:<8) %(logger:<10) "
			"%(short_source_location:<34) %(message)"
		};

		constexpr const char* CONSOLE_TIME_PATTERN{ "%H:%M:%S.%Qms" };
		constexpr const char* FILE_TIME_PATTERN{ "%Y-%m-%d %H:%M:%S.%Qns" };

		std::atomic<bool> g_initialised{ false };

		[[nodiscard]] Result<std::vector<std::shared_ptr<quill::Sink>>> create_sinks(const Options& options)
		{
			std::vector<std::shared_ptr<quill::Sink>> sinks{};
			sinks.reserve(2);

			if (options.console)
			{
				quill::ConsoleSinkConfig config{};
				config.set_colour_mode(
					options.colours ? quill::ConsoleSinkConfig::ColourMode::Automatic
					: quill::ConsoleSinkConfig::ColourMode::Never
				);
				config.set_stream("stderr");
				config.set_override_pattern_formatter_options(
					quill::PatternFormatterOptions{ CONSOLE_PATTERN, CONSOLE_TIME_PATTERN, quill::Timezone::LocalTime }
				);

				sinks.push_back(quill::Frontend::create_or_get_sink<quill::ConsoleSink>("rhapsody_console", config));
			}

			if (!options.log_file.empty())
			{
				const std::filesystem::path path{ options.log_file };

				if (path.has_parent_path())
				{
					std::error_code ec{};
					std::filesystem::create_directories(path.parent_path(), ec);

					if (ec)
					{
						return make_error_fmt(
							ErrorCode::LOG_INIT_FAILED,
							ec,
							"Failed to create log directory '{}'",
							path.parent_path().string()
						);
					}
				}

				quill::RotatingFileSinkConfig config{};
				config.set_open_mode('w');
				config.set_filename_append_option(quill::FilenameAppendOption::StartDateTime);
				config.set_rotation_max_file_size(options.max_file_size);
				config.set_max_backup_files(options.max_backup_files);

				sinks.push_back(quill::Frontend::create_or_get_sink<quill::RotatingFileSink>(options.log_file, config));
			}

			if (sinks.empty())
			{
				return make_error(
					ErrorCode::LOG_INIT_FAILED,
					"No log sinks configured (console disabled and log_file empty)"
				);
			}

			return sinks;
		}
	}

	Status init(const Options& options)
	{
		if (g_initialised.load(std::memory_order_acquire))
		{
			return success();
		}

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
		try
#endif
		{
			if (!options.calling_thread_name.empty())
			{
				name_current_thread(options.calling_thread_name.c_str());
			}

			auto sinks{ create_sinks(options) };

			if (!sinks)
			{
				return std::unexpected(std::move(sinks).error());
			}

			const bool has_file{ !options.log_file.empty() };

			const quill::PatternFormatterOptions pattern{
				has_file ? FILE_PATTERN : CONSOLE_PATTERN,
				has_file ? FILE_TIME_PATTERN : CONSOLE_TIME_PATTERN,
				quill::Timezone::LocalTime
			};

			std::array<Logger*, CATEGORY_COUNT> created{};

			for (usize i{}; i < CATEGORY_COUNT; ++i)
			{
				Logger* logger{ 
						quill::Frontend::create_or_get_logger(
						std::string{ category_name(static_cast<Category>(i)) },
						*sinks,
						pattern
					)
				};

				logger->set_log_level(options.default_level);

				if (options.backtrace_capacity > 0)
				{
					logger->init_backtrace(options.backtrace_capacity, quill::LogLevel::Error);
				}

				created[i] = logger;
			}

			quill::BackendOptions backend{};
			backend.thread_name = options.backend_thread_name;
			backend.check_printable_char = {};
			backend.error_notifier = [](const std::string& message)
				{
					std::fprintf(stderr, "[Rhapsody::Log backend] %s\n", message.c_str());
				};

			if (options.backend_cpu_affinity.has_value())
			{
				[](auto& target, u16 core)
					{
						if constexpr (requires { target.cpu_affinity = core; })
						{
							target.cpu_affinity = core;
						}
						else
						{
							target.cpu_affinity = { core };
						}
					}(backend, *options.backend_cpu_affinity);
			}

			if (options.crash_handler)
			{
				quill::SignalHandlerOptions signals{};
				signals.catchable_signals = { SIGABRT, SIGFPE, SIGILL, SIGSEGV };
				signals.logger_name = std::string{ category_name(Category::Core) };

				quill::Backend::start<quill::FrontendOptions>(backend, signals);
			}
			else
			{
				quill::Backend::start(backend);
			}

			quill::Frontend::preallocate();

			Detail::loggers = created;
			g_initialised.store(true, std::memory_order_release);
		}
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
		catch (const std::exception& e)
		{
			return make_error_fmt(ErrorCode::LOG_INIT_FAILED, "Quill initialisation failed: {}", e.what());
		}
#endif

		return success();
	}

	void shutdown() noexcept
	{
		if (!g_initialised.exchange(false, std::memory_order_acq_rel))
		{
			return;
		}

		Detail::loggers.fill(nullptr);

		quill::Backend::stop();
	}

	void flush() noexcept
	{
		if (!g_initialised.load(std::memory_order_acquire))
		{
			return;
		}

		if (Logger * core{ logger(Category::Core) })
		{
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
			try
			{
				core->flush_log();
			}
			catch (...)
			{
			}
#else
			core->flush_log();
#endif
		}
	}

	void set_level(Category category, Level level) noexcept
	{
		if (Logger * target{ logger(category) })
		{
			target->set_log_level(level);
		}
	}

	void set_level_all(Level level) noexcept
	{
		for (Logger* target : Detail::loggers)
		{
			if (target)
			{
				target->set_log_level(level);
			}
		}
	}

	void name_current_thread(const char* name) noexcept
	{
#if defined(_WIN32)
		const int required{ MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0) };

		if (required > 0)
		{
			std::array<wchar_t, 64> stack_buffer{};
			wchar_t* wide{ stack_buffer.data() };

			std::unique_ptr<wchar_t[]> heap_buffer{};

			if (required > static_cast<int>(std::size(stack_buffer)))
			{
				heap_buffer.reset(new (std::nothrow) wchar_t[static_cast<usize>(required)]);
				wide = heap_buffer.get();
			}

			if (wide && MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, required) > 0)
			{
				SetThreadDescription(GetCurrentThread(), wide);
			}
		}
#elif defined(__linux__)
		char truncated[16]{};
		std::snprintf(truncated, sizeof(truncated), "%s", name);
		pthread_setname_np(pthread_self(), truncated);
#elif defined(__APPLE__)
		pthread_setname_np(name);
#else
		(void)name;
#endif
	}

	void register_current_thread(const char* name) noexcept
	{
		name_current_thread(name);
		quill::Frontend::preallocate();
	}
}