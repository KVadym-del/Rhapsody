#pragma once

#include <imgui.h>

#include <string>
#include <string_view>
#include <utility>

namespace Rhapsody::Editor
{
	class EditorWindow
	{
	public:
		explicit EditorWindow(std::string title, ImGuiWindowFlags flags = ImGuiWindowFlags_None)
			: m_title{ std::move(title) }
			, m_flags{ flags }
		{}

		virtual ~EditorWindow() = default;

		EditorWindow(const EditorWindow&) = delete;
		EditorWindow& operator=(const EditorWindow&) = delete;
		EditorWindow(EditorWindow&&) = delete;
		EditorWindow& operator=(EditorWindow&&) = delete;

	public:
		[[nodiscard]] std::string_view title() const noexcept
		{
			return m_title;
		}

		[[nodiscard]] bool is_open() const noexcept
		{
			return m_open;
		}

		void set_open(bool open) noexcept
		{
			m_open = open;
		}

	protected:
		virtual void prepare() {}

		virtual void draw() = 0;

	private:
		friend class Editor;

		std::string      m_title{};
		ImGuiWindowFlags m_flags{};
		bool             m_open{ true };
	};
}
