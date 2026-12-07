#pragma once

#include "EditorWindow.hpp"
#include "StatsWindow.hpp"

#include <Expected.hpp>
#include <Renderer.hpp>
#include <Window.hpp>

#include <concepts>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

struct ImGuiContext;

namespace Rhapsody::Editor
{
	struct EditorDesc
	{
		const Window*       window{};
		Renderer::Renderer* renderer{};
	};

	class Editor final : private Renderer::IRenderOverlay
	{
	public:
		using SetupFunction = std::function<void(Editor& editor)>;

	public:
		~Editor() noexcept override;

		Editor(const Editor&) = delete;
		Editor& operator=(const Editor&) = delete;
		Editor(Editor&&) = delete;
		Editor& operator=(Editor&&) = delete;

	public:
		[[nodiscard]] static Result<std::unique_ptr<Editor>> create(const EditorDesc& desc);

		void setup(const SetupFunction& setup);

		template <std::derived_from<EditorWindow> T, typename... Args>
		T& add_window(Args&&... args)
		{
			std::unique_ptr<T> window{ std::make_unique<T>(std::forward<Args>(args)...) };
			T&                 added{ *window };

			m_windows.push_back(std::move(window));
			return added;
		}

		void update();

	private:
		explicit Editor(const EditorDesc& desc);

		[[nodiscard]] Status init();

		void record_copies(const Renderer::OverlayContext& context) override;
		void record_draws(const Renderer::OverlayContext& context) override;

		EditorDesc m_desc{};

		ImGuiContext* m_context{};
		bool          m_platformInitialized{};

		nri::ImguiInterface  m_imguiInterface{};
		nri::Imgui*          m_imgui{};
		nri::ImguiRenderData m_renderData{};
		bool                 m_hasRenderData{};

		std::vector<std::unique_ptr<EditorWindow>> m_windows{};
	};
}
