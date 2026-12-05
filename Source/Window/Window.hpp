#pragma once

#include <Types.hpp>
#include <Expected.hpp>

#include <DirectXMath.h>

#include <compare>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>


struct GLFWwindow;

#if defined(__linux__)
#if defined(APP_ENABLE_WAYLAND) || !defined(APP_ENABLE_XLIB)
#define RHAPSODY_WINDOW_WAYLAND 1
#endif
#if defined(APP_ENABLE_XLIB) || !defined(APP_ENABLE_WAYLAND)
#define RHAPSODY_WINDOW_X11 1
#endif
#endif

namespace Rhapsody
{
	enum class WindowPlatform : u8
	{
		Any,
		Win32,
		Cocoa,
		X11,
		Wayland,
	};

	[[nodiscard]] constexpr std::string_view to_string(WindowPlatform platform) noexcept
	{
		switch (platform)
		{
			case WindowPlatform::Any:     return "Any";
			case WindowPlatform::Win32:   return "Win32";
			case WindowPlatform::Cocoa:   return "Cocoa";
			case WindowPlatform::X11:     return "X11";
			case WindowPlatform::Wayland: return "Wayland";
		}

		return "Unknown";
	}

	[[nodiscard]] constexpr std::string_view format_as(WindowPlatform platform) noexcept
	{
		return to_string(platform);
	}

	struct WindowDesc
	{
		std::string                    title{ "Rhapsody" };
		u32                            width{};
		u32                            height{};
		std::optional<DirectX::XMINT2> position{};
		bool                           maximized{};
		bool                           resizable{};
		bool                           visible{ true };
		WindowPlatform                 platform{ WindowPlatform::Any };
	};

	struct WindowPlacement
	{
		std::optional<DirectX::XMINT2> position{};
		DirectX::XMUINT2               extent{};
		bool                           maximized{};
	};

	struct NativeWindowHandles
	{
		WindowPlatform platform{ WindowPlatform::Any };

		void* win32_hwnd{};

		void* x11_display{};
		u64   x11_window{};

		void* wayland_display{};
		void* wayland_surface{};

		void* cocoa_window{};
	};

	class Window
	{
	public:
		using FramebufferSizeCallback = std::function<void(u32 width, u32 height)>;
		using KeyCallback = std::function<void(i32 key, i32 scancode, i32 action, i32 mods)>;
		using CursorPosCallback = std::function<void(f64 x, f64 y)>;
		using MouseButtonCallback = std::function<void(i32 button, i32 action, i32 mods)>;
		using ScrollCallback = std::function<void(f64 x_offset, f64 y_offset)>;
		using FrameFunction = std::function<Expected::Status()>;

	public:
		~Window() noexcept;

		Window(const Window&) = delete;
		Window& operator=(const Window&) = delete;
		Window(Window&&) = delete;
		Window& operator=(Window&&) = delete;

	public:
		[[nodiscard]] static Expected::Result<std::unique_ptr<Window>> create(const WindowDesc& desc = {});

		[[nodiscard]] Expected::Status loop(const FrameFunction& draw_frame);

		void poll_events() noexcept;
		void wait_events() noexcept;

		[[nodiscard]] bool should_close() const noexcept;
		void               request_close() noexcept;

		[[nodiscard]] DirectX::XMUINT2 framebuffer_extent() const noexcept
		{
			return m_framebufferExtent;
		}

		[[nodiscard]] DirectX::XMUINT2 window_extent() const noexcept
		{
			return m_windowExtent;
		}

		[[nodiscard]] bool is_minimized() const noexcept
		{
			return m_framebufferExtent.x == 0 || m_framebufferExtent.y == 0;
		}

		[[nodiscard]] WindowPlacement placement() const noexcept;

		[[nodiscard]] bool consume_resize() noexcept
		{
			return std::exchange(m_resized, false);
		}

		[[nodiscard]] WindowPlatform platform() const noexcept
		{
			return m_platform;
		}

		[[nodiscard]] std::string_view title() const noexcept
		{
			return m_title;
		}

		void set_title(std::string_view title);

		[[nodiscard]] NativeWindowHandles native_handles() const noexcept;

		[[nodiscard]] GLFWwindow* get_glfw_window() const noexcept
		{
			return m_window;
		}

		void set_framebuffer_size_callback(FramebufferSizeCallback callback) noexcept
		{
			m_framebufferSizeCallback = std::move(callback);
		}

		void set_key_callback(KeyCallback callback) noexcept
		{
			m_keyCallback = std::move(callback);
		}

		void set_cursor_pos_callback(CursorPosCallback callback) noexcept
		{
			m_cursorPosCallback = std::move(callback);
		}

		void set_mouse_button_callback(MouseButtonCallback callback) noexcept
		{
			m_mouseButtonCallback = std::move(callback);
		}

		void set_scroll_callback(ScrollCallback callback) noexcept
		{
			m_scrollCallback = std::move(callback);
		}

	private:
		explicit Window(const WindowDesc& desc);

		[[nodiscard]] bool supports_position() const noexcept
		{
			return m_platform != WindowPlatform::Wayland;
		}

		[[nodiscard]] bool is_restored() const noexcept;
		void               place(const std::optional<DirectX::XMINT2>& requested) noexcept;
		void               record_restored_geometry() noexcept;

		static void glfw_framebuffer_size_callback(GLFWwindow* window, i32 width, i32 height) noexcept;
		static void glfw_window_size_callback(GLFWwindow* window, i32 width, i32 height) noexcept;
		static void glfw_window_pos_callback(GLFWwindow* window, i32 x, i32 y) noexcept;
		static void glfw_window_maximize_callback(GLFWwindow* window, i32 maximized) noexcept;
		static void glfw_key_callback(GLFWwindow* window, i32 key, i32 scancode, i32 action, i32 mods) noexcept;
		static void glfw_cursor_pos_callback(GLFWwindow* window, f64 x, f64 y) noexcept;
		static void glfw_mouse_button_callback(GLFWwindow* window, i32 button, i32 action, i32 mods) noexcept;
		static void glfw_scroll_callback(GLFWwindow* window, f64 x_offset, f64 y_offset) noexcept;

		std::string		 m_title{};
		GLFWwindow*		 m_window{};
		bool             m_holdsGlfw{};
		bool             m_resized{};
		WindowPlatform   m_platform{ WindowPlatform::Any };
		DirectX::XMUINT2 m_windowExtent{};
		DirectX::XMUINT2 m_framebufferExtent{};
		DirectX::XMINT2  m_restoredPosition{};
		DirectX::XMUINT2 m_restoredExtent{};
		bool             m_maximized{};

		FramebufferSizeCallback m_framebufferSizeCallback{};
		KeyCallback             m_keyCallback{};
		CursorPosCallback       m_cursorPosCallback{};
		MouseButtonCallback     m_mouseButtonCallback{};
		ScrollCallback          m_scrollCallback{};
	};
}
