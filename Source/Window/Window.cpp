#include "Window.hpp"

#include "../Core/Log.hpp"

#include <algorithm>
#include <limits>
#include <system_error>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#if defined(RHAPSODY_WINDOW_X11)
#define GLFW_EXPOSE_NATIVE_X11
#endif
#if defined(RHAPSODY_WINDOW_WAYLAND)
#define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#include <GLFW/glfw3native.h>

#if defined(RHAPSODY_WINDOW_X11)
#undef Status
#endif

static_assert(
	GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4),
	"Window requires GLFW 3.4+ (runtime platform selection)"
);

namespace Rhapsody
{
	namespace
	{
		using Log::Category;

		[[nodiscard]] constexpr const char* glfw_error_name(i32 code) noexcept
		{
			switch (code)
			{
				case GLFW_NO_ERROR:              return "NO_ERROR";
				case GLFW_NOT_INITIALIZED:       return "NOT_INITIALIZED";
				case GLFW_NO_CURRENT_CONTEXT:    return "NO_CURRENT_CONTEXT";
				case GLFW_INVALID_ENUM:          return "INVALID_ENUM";
				case GLFW_INVALID_VALUE:         return "INVALID_VALUE";
				case GLFW_OUT_OF_MEMORY:         return "OUT_OF_MEMORY";
				case GLFW_API_UNAVAILABLE:       return "API_UNAVAILABLE";
				case GLFW_VERSION_UNAVAILABLE:   return "VERSION_UNAVAILABLE";
				case GLFW_PLATFORM_ERROR:        return "PLATFORM_ERROR";
				case GLFW_FORMAT_UNAVAILABLE:    return "FORMAT_UNAVAILABLE";
				case GLFW_NO_WINDOW_CONTEXT:     return "NO_WINDOW_CONTEXT";
				case GLFW_CURSOR_UNAVAILABLE:    return "CURSOR_UNAVAILABLE";
				case GLFW_FEATURE_UNAVAILABLE:   return "FEATURE_UNAVAILABLE";
				case GLFW_FEATURE_UNIMPLEMENTED: return "FEATURE_UNIMPLEMENTED";
				case GLFW_PLATFORM_UNAVAILABLE:  return "PLATFORM_UNAVAILABLE";
				default:                         return "UNKNOWN";
			}
		}

		class GlfwErrorCategory final : public std::error_category
		{
		public:
			constexpr GlfwErrorCategory() noexcept = default;

			[[nodiscard]] const char* name() const noexcept override
			{
				return "glfw";
			}

			[[nodiscard]] std::string message(i32 value) const override
			{
				return glfw_error_name(value);
			}

			[[nodiscard]] std::error_condition default_error_condition(i32 value) const noexcept override
			{
				switch (value)
				{
					case GLFW_INVALID_ENUM:
					case GLFW_INVALID_VALUE:         return std::errc::invalid_argument;
					case GLFW_OUT_OF_MEMORY:         return std::errc::not_enough_memory;
					case GLFW_API_UNAVAILABLE:
					case GLFW_FEATURE_UNAVAILABLE:
					case GLFW_FEATURE_UNIMPLEMENTED:
					case GLFW_PLATFORM_UNAVAILABLE:  return std::errc::not_supported;
					default:                         return { value, *this };
				}
			}
		};

		constinit const GlfwErrorCategory g_glfw_category{};

		[[nodiscard]] std::unexpected<Error> glfw_error(
			ErrorCode            code,
			std::string_view     what,
			std::source_location location = std::source_location::current()
		)
		{
			const char* description{};
			const i32   glfw_code{ glfwGetError(&description) };

			return make_error_fmt_at(
				location,
				code,
				std::error_code{ glfw_code, g_glfw_category },
				"{}: {}",
				what,
				description ? description : "no description"
			);
		}

		void glfw_error_callback(i32 code, const char* description) noexcept
		{
			RH_LOG_ERROR(Category::Window, "GLFW {} ({:#x}): {}", glfw_error_name(code), code, description ? description : "");
		}

		u32 g_glfw_users{ 0 };

		[[nodiscard]] WindowPlatform platform_from_glfw(i32 platform) noexcept
		{
			switch (platform)
			{
				case GLFW_PLATFORM_WIN32:   return WindowPlatform::Win32;
				case GLFW_PLATFORM_COCOA:   return WindowPlatform::Cocoa;
				case GLFW_PLATFORM_X11:     return WindowPlatform::X11;
				case GLFW_PLATFORM_WAYLAND: return WindowPlatform::Wayland;
				default:                    return WindowPlatform::Any;
			}
		}

		[[nodiscard]] Result<i32> select_glfw_platform(WindowPlatform requested)
		{
			const auto check{ [](i32 glfw_platform, WindowPlatform platform) -> Result<i32>
			{
				if (!glfwPlatformSupported(glfw_platform))
				{
					return make_error_fmt(
						ErrorCode::WINDOW_PLATFORM_UNSUPPORTED,
						"{} is not supported by this GLFW build",
						to_string(platform)
					);
				}

				return glfw_platform;
			} };

			switch (requested)
			{
				case WindowPlatform::Any:
#if defined(RHAPSODY_WINDOW_WAYLAND) && !defined(RHAPSODY_WINDOW_X11)
				return check(GLFW_PLATFORM_WAYLAND, WindowPlatform::Wayland);
#elif defined(RHAPSODY_WINDOW_X11) && !defined(RHAPSODY_WINDOW_WAYLAND)
				return check(GLFW_PLATFORM_X11, WindowPlatform::X11);
#else
				return GLFW_ANY_PLATFORM;
#endif

#if defined(RHAPSODY_WINDOW_WAYLAND)
				case WindowPlatform::Wayland: return check(GLFW_PLATFORM_WAYLAND, requested);
#endif
#if defined(RHAPSODY_WINDOW_X11)
				case WindowPlatform::X11: return check(GLFW_PLATFORM_X11, requested);
#endif
#if defined(_WIN32)
				case WindowPlatform::Win32: return check(GLFW_PLATFORM_WIN32, requested);
#endif
#if defined(__APPLE__)
				case WindowPlatform::Cocoa: return check(GLFW_PLATFORM_COCOA, requested);
#endif
				default:
				return make_error_fmt(
					ErrorCode::WINDOW_PLATFORM_UNSUPPORTED,
					"window platform {} is not enabled in this build",
					to_string(requested)
				);
			}
		}

		[[nodiscard]] Status init_glfw(WindowPlatform requested)
		{
			RH_TRY_QUIET(const i32 glfw_platform, select_glfw_platform(requested));

			glfwSetErrorCallback(glfw_error_callback);
			glfwInitHint(GLFW_PLATFORM, glfw_platform);

			if (!glfwInit())
			{
				return glfw_error(ErrorCode::GLFW_INITIALIZATION_FAILED, "glfwInit failed");
			}

			++g_glfw_users;

			RH_LOG_INFO(
				Category::Window,
				"GLFW {} initialised on {}",
				glfwGetVersionString(),
				to_string(platform_from_glfw(glfwGetPlatform()))
			);

			return success();
		}

		[[nodiscard]] Status acquire_glfw(WindowPlatform requested)
		{
			if (g_glfw_users > 0)
			{
				const auto active{ platform_from_glfw(glfwGetPlatform()) };

				if (requested != WindowPlatform::Any && requested != active)
				{
					return make_error_fmt(
						ErrorCode::WINDOW_INIT_FAILED,
						"GLFW already runs on {}, cannot open a {} window",
						to_string(active),
						to_string(requested)
					);
				}

				++g_glfw_users;
				return success();
			}

			Status status{ init_glfw(requested) };

			if (!status && requested != WindowPlatform::Any && status.error().is(std::errc::not_supported))
			{
				RH_LOG_WARN(Category::Window, "{} unavailable ({:s}), letting GLFW choose a platform", to_string(requested), status.error());
				status = init_glfw(WindowPlatform::Any);
			}

			return status;
		}

		void release_glfw() noexcept
		{
			if (g_glfw_users > 0 && --g_glfw_users == 0)
			{
				glfwTerminate();
				RH_LOG_DEBUG(Category::Window, "GLFW terminated");
			}
		}

		[[nodiscard]] DirectX::XMUINT2 to_extent(i32 width, i32 height) noexcept
		{
			return { static_cast<u32>(width > 0 ? width : 0), static_cast<u32>(height > 0 ? height : 0) };
		}

		[[nodiscard]] Window* self(GLFWwindow* window) noexcept
		{
			return static_cast<Window*>(glfwGetWindowUserPointer(window));
		}

		[[nodiscard]] bool title_bar_reachable(DirectX::XMINT2 position, i32 width, i32 frame_top) noexcept
		{
			constexpr i32 MIN_GRAB_WIDTH{ 100 };
			constexpr i32 MIN_GRAB_HEIGHT{ 8 };
			constexpr i32 CLIENT_GRAB_HEIGHT{ 16 };

			const i32 strip_left{ position.x };
			const i32 strip_right{ position.x + width };
			const i32 strip_top{ position.y - frame_top };
			const i32 strip_bottom{ position.y + CLIENT_GRAB_HEIGHT };

			i32           count{};
			GLFWmonitor** monitors{ glfwGetMonitors(&count) };

			for (i32 i{}; i < count; ++i)
			{
				i32 x{}, y{}, w{}, h{};
				glfwGetMonitorWorkarea(monitors[i], &x, &y, &w, &h);

				const i32 overlap_x{ std::min(strip_right, x + w) - std::max(strip_left, x) };
				const i32 overlap_y{ std::min(strip_bottom, y + h) - std::max(strip_top, y) };

				if (overlap_x >= std::min(MIN_GRAB_WIDTH, width) && overlap_y >= MIN_GRAB_HEIGHT)
				{
					return true;
				}
			}

			return false;
		}
	}


	Window::Window(const WindowDesc& desc)
		: m_title{ desc.title }
	{}

	Result<std::unique_ptr<Window>> Window::create(const WindowDesc& desc)
	{
		constexpr u32 MAX_EXTENT{ static_cast<u32>(std::numeric_limits<i32>::max()) };

		if (desc.width == 0 || desc.height == 0 || desc.width > MAX_EXTENT || desc.height > MAX_EXTENT)
		{
			return make_error_fmt(ErrorCode::INVALID_WINDOW_EXTENT, "invalid window size {}x{}", desc.width, desc.height);
		}

		std::unique_ptr<Window> window{ new Window{ desc } };

		RH_CHECK_QUIET(acquire_glfw(desc.platform));
		window->m_holdsGlfw = true;

		glfwDefaultWindowHints();
		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
		glfwWindowHint(GLFW_RESIZABLE, desc.resizable ? GLFW_TRUE : GLFW_FALSE);
		glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

		window->m_window = glfwCreateWindow(
			static_cast<i32>(desc.width),
			static_cast<i32>(desc.height),
			window->m_title.c_str(),
			nullptr,
			nullptr
		);

		if (!window->m_window)
		{
			return glfw_error(ErrorCode::GLFW_FAILED_TO_CREATE_WINDOW, "glfwCreateWindow failed");
		}

		GLFWwindow* handle{ window->m_window };
		glfwSetWindowUserPointer(handle, window.get());

		window->m_platform = platform_from_glfw(glfwGetPlatform());

		glfwSetFramebufferSizeCallback(handle, glfw_framebuffer_size_callback);
		glfwSetWindowSizeCallback(handle, glfw_window_size_callback);
		glfwSetWindowPosCallback(handle, glfw_window_pos_callback);
		glfwSetWindowMaximizeCallback(handle, glfw_window_maximize_callback);
		glfwSetKeyCallback(handle, glfw_key_callback);
		glfwSetCursorPosCallback(handle, glfw_cursor_pos_callback);
		glfwSetMouseButtonCallback(handle, glfw_mouse_button_callback);
		glfwSetScrollCallback(handle, glfw_scroll_callback);

		window->place(desc.position);
		window->record_restored_geometry();

		if (desc.visible)
		{
			glfwShowWindow(handle);
		}

		if (desc.maximized && desc.resizable)
		{
			glfwMaximizeWindow(handle);
			window->m_maximized = true;
		}

		i32 width{}, height{};
		glfwGetWindowSize(handle, &width, &height);
		window->m_windowExtent = to_extent(width, height);

		glfwGetFramebufferSize(handle, &width, &height);
		window->m_framebufferExtent = to_extent(width, height);

		RH_LOG_INFO(
			Category::Window,
			"window '{}' created: {}x{} at ({}, {}){}, framebuffer {}x{}, {}",
			window->m_title,
			window->m_windowExtent.x,
			window->m_windowExtent.y,
			window->m_restoredPosition.x,
			window->m_restoredPosition.y,
			window->m_maximized ? " maximized" : "",
			window->m_framebufferExtent.x,
			window->m_framebufferExtent.y,
			to_string(window->m_platform)
		);

		return window;
	}

	Window::~Window() noexcept
	{
		if (m_window)
		{
			glfwDestroyWindow(m_window);
			m_window = nullptr;
		}

		if (m_holdsGlfw)
		{
			release_glfw();
		}
	}


	Status Window::loop(const FrameFunction& draw_frame)
	{
		while (!should_close())
		{
			poll_events();

			if (is_minimized())
			{
				wait_events();
				continue;
			}

			if (auto status{ draw_frame() }; !status) [[unlikely]]
			{
				return status;
			}
		}

		return success();
	}

	void Window::poll_events() noexcept
	{
		glfwPollEvents();
	}

	void Window::wait_events() noexcept
	{
		glfwWaitEvents();
	}

	bool Window::should_close() const noexcept
	{
		return glfwWindowShouldClose(m_window) == GLFW_TRUE;
	}

	void Window::request_close() noexcept
	{
		glfwSetWindowShouldClose(m_window, GLFW_TRUE);
	}

	void Window::set_title(std::string_view title)
	{
		m_title.assign(title);
		glfwSetWindowTitle(m_window, m_title.c_str());
	}

	WindowPlacement Window::placement() const noexcept
	{
		WindowPlacement result{ .extent = m_restoredExtent, .maximized = m_maximized };

		if (supports_position())
		{
			result.position = m_restoredPosition;
		}

		return result;
	}

	bool Window::is_restored() const noexcept
	{
		return glfwGetWindowAttrib(m_window, GLFW_MAXIMIZED) == GLFW_FALSE && glfwGetWindowAttrib(m_window, GLFW_ICONIFIED) == GLFW_FALSE;
	}

	void Window::place(const std::optional<DirectX::XMINT2>& requested) noexcept
	{
		if (!supports_position())
		{
			return;
		}

		i32 frame_left{}, frame_top{}, frame_right{}, frame_bottom{};
		glfwGetWindowFrameSize(m_window, &frame_left, &frame_top, &frame_right, &frame_bottom);

		i32 width{}, height{};
		glfwGetWindowSize(m_window, &width, &height);

		if (requested)
		{
			if (title_bar_reachable(*requested, width, frame_top))
			{
				glfwSetWindowPos(m_window, requested->x, requested->y);
				return;
			}

			RH_LOG_WARN(Category::Window, "saved window position ({}, {}) is off-screen, centring instead", requested->x, requested->y);
		}

		GLFWmonitor* monitor{ glfwGetPrimaryMonitor() };

		if (!monitor)
		{
			return;
		}

		i32 area_x{}, area_y{}, area_width{}, area_height{};
		glfwGetMonitorWorkarea(monitor, &area_x, &area_y, &area_width, &area_height);

		const i32 outer_width{ width + frame_left + frame_right };
		const i32 outer_height{ height + frame_top + frame_bottom };

		glfwSetWindowPos(
			m_window,
			area_x + std::max(0, (area_width - outer_width) / 2) + frame_left,
			area_y + std::max(0, (area_height - outer_height) / 2) + frame_top
		);
	}

	void Window::record_restored_geometry() noexcept
	{
		if (!is_restored())
		{
			return;
		}

		i32 width{}, height{};
		glfwGetWindowSize(m_window, &width, &height);

		if (width > 0 && height > 0)
		{
			m_restoredExtent = to_extent(width, height);
		}

		if (supports_position())
		{
			glfwGetWindowPos(m_window, &m_restoredPosition.x, &m_restoredPosition.y);
		}
	}


	void Window::glfw_framebuffer_size_callback(GLFWwindow* glfwWindow, i32 width, i32 height) noexcept
	{
		if (Window * window{ self(glfwWindow) })
		{
			const DirectX::XMUINT2 extent{ to_extent(width, height) };

			if (extent != window->m_framebufferExtent)
			{
				window->m_framebufferExtent = extent;
				window->m_resized = true;

				RH_LOG_DEBUG(Category::Window, "framebuffer resized to {}x{}", extent.x, extent.y);

				if (window->m_framebufferSizeCallback)
				{
					window->m_framebufferSizeCallback(extent.x, extent.y);
				}
			}
		}
	}

	void Window::glfw_window_size_callback(GLFWwindow* glfwWindow, i32 width, i32 height) noexcept
	{
		if (Window * window{ self(glfwWindow) })
		{
			window->m_windowExtent = to_extent(width, height);
			window->record_restored_geometry();
		}
	}

	void Window::glfw_window_pos_callback(GLFWwindow* glfwWindow, i32, i32) noexcept
	{
		if (Window * window{ self(glfwWindow) })
		{
			window->record_restored_geometry();
		}
	}

	void Window::glfw_window_maximize_callback(GLFWwindow* glfwWindow, i32 maximized) noexcept
	{
		if (Window * window{ self(glfwWindow) })
		{
			window->m_maximized = maximized == GLFW_TRUE;
		}
	}

	void Window::glfw_key_callback(GLFWwindow* glfwWindow, i32 key, i32 scancode, i32 action, i32 mods) noexcept
	{
		if (Window* window{ self(glfwWindow) }; window && window->m_keyCallback)
		{
			window->m_keyCallback(key, scancode, action, mods);
		}
	}

	void Window::glfw_cursor_pos_callback(GLFWwindow* glfwWindow, double x, double y) noexcept
	{
		if (Window* window{ self(glfwWindow) }; window && window->m_cursorPosCallback)
		{
			window->m_cursorPosCallback(x, y);
		}
	}

	void Window::glfw_mouse_button_callback(GLFWwindow* glfwWindow, i32 button, i32 action, i32 mods) noexcept
	{
		if (Window* window{ self(glfwWindow) }; window && window->m_mouseButtonCallback)
		{
			window->m_mouseButtonCallback(button, action, mods);
		}
	}

	void Window::glfw_scroll_callback(GLFWwindow* glfwWindow, double x_offset, double y_offset) noexcept
	{
		if (Window* window{ self(glfwWindow) }; window && window->m_scrollCallback)
		{
			window->m_scrollCallback(x_offset, y_offset);
		}
	}

	NativeWindowHandles Window::native_handles() const noexcept
	{
		NativeWindowHandles handles{ .platform = m_platform };

		switch (m_platform)
		{
#if defined(_WIN32)
			case WindowPlatform::Win32:
			handles.win32_hwnd = glfwGetWin32Window(m_window);
			break;
#endif
#if defined(RHAPSODY_WINDOW_X11)
			case WindowPlatform::X11:
			handles.x11_display = glfwGetX11Display();
			handles.x11_window = static_cast<u64>(glfwGetX11Window(m_window));
			break;
#endif
#if defined(RHAPSODY_WINDOW_WAYLAND)
			case WindowPlatform::Wayland:
			handles.wayland_display = glfwGetWaylandDisplay();
			handles.wayland_surface = glfwGetWaylandWindow(m_window);
			break;
#endif
			default:
			break;
		}

		return handles;
	}
}
