#include "Editor.hpp"

#include <Log.hpp>

#include <imgui_impl_glfw.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace Rhapsody::Editor
{
	namespace
	{
		using Log::Category;
	}

	Editor::Editor(const EditorDesc& desc)
		: m_desc{ desc }
	{}

	Editor::~Editor() noexcept
	{
		if (m_desc.renderer)
		{
			m_desc.renderer->set_overlay(nullptr);

			m_desc.renderer->wait_idle();
		}

		m_windows.clear();

		if (m_imgui)
		{
			m_imguiInterface.DestroyImgui(m_imgui);
		}

		if (m_context)
		{
			ImGui::SetCurrentContext(m_context);

			if (m_platformInitialized)
			{
				ImGui_ImplGlfw_Shutdown();
			}

			ImGui::DestroyContext(m_context);
		}
	}

	Result<std::unique_ptr<Editor>> Editor::create(const EditorDesc& desc)
	{
		if (!desc.window || !desc.renderer)
		{
			return make_error(ErrorCode::INVALID_ARGUMENT, "EditorDesc::window and EditorDesc::renderer must be set");
		}

		std::unique_ptr<Editor> editor{ new Editor{ desc } };
		RH_CHECK_QUIET(editor->init());

		return editor;
	}

	Status Editor::init()
	{
		IMGUI_CHECKVERSION();

		m_context = ImGui::CreateContext();
		ImGui::SetCurrentContext(m_context);

		ImGuiIO& io{ ImGui::GetIO() };
		io.IniFilename = nullptr;  // no imgui.ini in the working directory
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.BackendRendererName = "NRI";
		io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
		io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

		ImGui::StyleColorsDark();

		GLFWwindow* const glfwWindow{ m_desc.window->get_glfw_window() };

		f32 scaleX{ 1.0f };
		f32 scaleY{ 1.0f };
		glfwGetWindowContentScale(glfwWindow, &scaleX, &scaleY);

		ImGuiStyle& style{ ImGui::GetStyle() };
		style.ScaleAllSizes(scaleX);
		style.FontScaleDpi = scaleX;

		if (!ImGui_ImplGlfw_InitForOther(glfwWindow, true))
		{
			return make_error(ErrorCode::EDITOR_INIT_FAILED, "ImGui GLFW platform backend");
		}

		m_platformInitialized = true;

		nri::Device& device{ m_desc.renderer->device() };

		RH_CHECK_QUIET(NRI::nri_check(
			nri::nriGetInterface(device, NRI_INTERFACE(nri::ImguiInterface), &m_imguiInterface),
			ErrorCode::NRI_GET_INTERFACE_FAILED,
			"ImguiInterface"
		));

		const nri::ImguiDesc imguiDesc{};
		RH_CHECK_QUIET(NRI::nri_check(m_imguiInterface.CreateImgui(device, imguiDesc, m_imgui), ErrorCode::NRI_IMGUI_CREATION_FAILED, "ImGui renderer"));

		m_desc.renderer->set_overlay(this);

		RH_LOG_INFO(Category::Editor, "editor ready, ImGui {}, content scale {:.2f}", IMGUI_VERSION, scaleX);
		return success();
	}

	void Editor::setup(const SetupFunction& setup)
	{
		if (setup)
		{
			ImGui::SetCurrentContext(m_context);
			setup(*this);
		}
	}

	void Editor::update()
	{
		ImGui::SetCurrentContext(m_context);

		ImGui_ImplGlfw_NewFrame();
		ImGui::NewFrame();

		for (const std::unique_ptr<EditorWindow>& window : m_windows)
		{
			if (!window->m_open)
			{
				continue;
			}

			window->prepare();

			if (ImGui::Begin(window->m_title.c_str(), &window->m_open, window->m_flags))
			{
				window->draw();
			}

			ImGui::End();
		}

		ImGui::Render();
	}

	void Editor::record_copies(const Renderer::OverlayContext& context)
	{
		m_hasRenderData = false;

		ImGui::SetCurrentContext(m_context);
		ImDrawData* const drawData{ ImGui::GetDrawData() };

		if (!drawData || !drawData->Valid)
		{
			return;
		}

		const ImVector<ImTextureData*>* const textures{ drawData->Textures };

		const nri::CopyImguiDataDesc copyDesc{
			.drawLists = drawData->CmdLists.Data,
			.drawListNum = static_cast<u32>(drawData->CmdLists.Size),
			.textures = textures ? textures->Data : nullptr,
			.textureNum = textures ? static_cast<u32>(textures->Size) : 0u,
		};

		m_imguiInterface.CmdCopyImguiData(context.command_buffer, context.streamer, *m_imgui, copyDesc, m_renderData);

		m_hasRenderData = drawData->DisplaySize.x >= 1.0f && drawData->DisplaySize.y >= 1.0f;
	}

	void Editor::record_draws(const Renderer::OverlayContext& context)
	{
		if (!std::exchange(m_hasRenderData, false))
		{
			return;
		}

		ImGui::SetCurrentContext(m_context);
		const ImDrawData* const drawData{ ImGui::GetDrawData() };

		const nri::DrawImguiDesc drawDesc{
			.displaySize = { static_cast<nri::Dim_t>(drawData->DisplaySize.x), static_cast<nri::Dim_t>(drawData->DisplaySize.y) },
			.hdrScale = 1.0f,
			.attachmentFormat = context.attachment_format,
			.linearColor = context.linear_color,
		};

		m_imguiInterface.CmdDrawImgui(context.command_buffer, m_renderData, drawDesc);
	}
}
