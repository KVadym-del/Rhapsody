#pragma once

#include "EditorWindow.hpp"

#include <Types.hpp>

#include <array>

namespace Rhapsody::Editor
{
	class StatsWindow final : public EditorWindow
	{
	public:
		StatsWindow();

	protected:
		void prepare() override;
		void draw() override;

	private:
		static constexpr usize HISTORY_SIZE{ 120 };

		std::array<f32, HISTORY_SIZE> m_frameTimes{};
		usize                         m_offset{};
	};
}
