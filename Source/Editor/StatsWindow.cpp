#include "StatsWindow.hpp"

#include <algorithm>

namespace Rhapsody::Editor
{
	namespace
	{
		constexpr f32 CORNER_PADDING{ 10.0f };

		constexpr ImGuiWindowFlags OVERLAY_FLAGS{
			ImGuiWindowFlags_NoDecoration |
			ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_AlwaysAutoResize |
			ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoFocusOnAppearing |
			ImGuiWindowFlags_NoNav |
			ImGuiWindowFlags_NoMove
		};
	}

	StatsWindow::StatsWindow()
		: EditorWindow{ "Stats", OVERLAY_FLAGS }
	{}

	void StatsWindow::prepare()
	{
		const ImGuiViewport* viewport{ ImGui::GetMainViewport() };

		ImGui::SetNextWindowPos({ viewport->WorkPos.x + CORNER_PADDING, viewport->WorkPos.y + CORNER_PADDING }, ImGuiCond_Always);
		ImGui::SetNextWindowBgAlpha(0.35f);
	}

	void StatsWindow::draw()
	{
		const ImGuiIO& io{ ImGui::GetIO() };

		m_frameTimes[m_offset] = io.DeltaTime * 1000.0f;
		m_offset = (m_offset + 1) % HISTORY_SIZE;

		const f32 fps{ io.Framerate };
		const f32 frameMs{ fps > 0.0f ? 1000.0f / fps : 0.0f };
		const f32 worstMs{ *std::ranges::max_element(m_frameTimes) };

		ImGui::Text("%.0f FPS", fps);
		ImGui::Text("%.2f ms (worst %.2f)", frameMs, worstMs);

		ImGui::PlotLines(
			"##frame_times",
			m_frameTimes.data(),
			static_cast<int>(HISTORY_SIZE),
			static_cast<int>(m_offset),
			nullptr,
			0.0f,
			std::max(worstMs, 1.0f),
			{ 180.0f, 40.0f }
		);
	}
}
