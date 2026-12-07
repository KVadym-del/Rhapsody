#include "Renderer.hpp"

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

#include "../Core/Log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>
#include <array>
#include <span>
#include <string_view>
#include <fstream>
#include <type_traits>

#include <DirectXMath.h>

#if defined(_WIN32)
extern "C" __declspec(dllimport) int __stdcall IsDebuggerPresent();
#endif

namespace Rhapsody::Renderer
{
	namespace
	{
		using Log::Category;

		constexpr u32 GLOBAL_DESCRIPTOR_SET{ 0 };
		constexpr f32 CLEAR_DEPTH{ 0.0f };
		constexpr nri::ClearValue CLEAR_COLOR{ .color = { .f = { 0.1f, 0.1f, 0.12f, 1.0f } } };

		constexpr Assets::VkBindingShifts VK_SHIFTS{};
		constexpr nri::VKBindingOffsets   VK_BINDING_OFFSETS{ VK_SHIFTS.sampler, VK_SHIFTS.texture, VK_SHIFTS.constant_buffer, VK_SHIFTS.storage };

		constexpr u64 STREAMER_HOST_DATA_CAPACITY{ 1024 * 1024 };

		struct alignas(16) GlobalConstantBufferLayout
		{
			DirectX::XMFLOAT4X4 gWorldToClip;
			DirectX::XMFLOAT4   gCameraPos;
			DirectX::XMFLOAT4   gPositionScale;
			DirectX::XMFLOAT4   gPositionOffset;
			DirectX::XMFLOAT4   gUvScaleOffset;
			DirectX::XMFLOAT4   gLightDirection;
		};

		static_assert(offsetof(GlobalConstantBufferLayout, gWorldToClip) == 0);
		static_assert(offsetof(GlobalConstantBufferLayout, gCameraPos) == 64, "must match the HLSL packing");
		static_assert(offsetof(GlobalConstantBufferLayout, gLightDirection) == 128, "must match the HLSL packing");
		static_assert(sizeof(GlobalConstantBufferLayout) % 16 == 0, "cbuffers are made of 16-byte registers");

#if defined(NDEBUG)
		constexpr bool SHADER_DEBUG{ false };
#else
		constexpr bool SHADER_DEBUG{ true };
#endif

		[[nodiscard]] constexpr Assets::ShaderTarget shader_target(nri::GraphicsAPI api) noexcept
		{
			switch (api)
			{
				case nri::GraphicsAPI::D3D11: return Assets::ShaderTarget::DXBC;
				case nri::GraphicsAPI::VK:    return Assets::ShaderTarget::SPIRV;
				default:                      return Assets::ShaderTarget::DXIL;
			}
		}

		[[nodiscard]] constexpr nri::StageBits to_nri(Assets::ShaderStage stage) noexcept
		{
			switch (stage)
			{
				case Assets::ShaderStage::Vertex:         return nri::StageBits::VERTEX_SHADER;
				case Assets::ShaderStage::Fragment:       return nri::StageBits::FRAGMENT_SHADER;
				case Assets::ShaderStage::Compute:        return nri::StageBits::COMPUTE_SHADER;
				case Assets::ShaderStage::Geometry:       return nri::StageBits::GEOMETRY_SHADER;
				case Assets::ShaderStage::TessControl:    return nri::StageBits::TESS_CONTROL_SHADER;
				case Assets::ShaderStage::TessEvaluation: return nri::StageBits::TESS_EVALUATION_SHADER;
				case Assets::ShaderStage::Mesh:           return nri::StageBits::MESH_SHADER;
				case Assets::ShaderStage::Task:           return nri::StageBits::TASK_SHADER;
				case Assets::ShaderStage::Unknown:        break;
			}
			return nri::StageBits::NONE;
		}

		[[nodiscard]] constexpr u8 shading_rate(u8 x_log_size, u8 y_log_size) noexcept
		{
			return static_cast<u8>((x_log_size << 2) | y_log_size);
		}

		[[nodiscard]] constexpr nri::GraphicsAPI to_nri(Config::GraphicsApi api) noexcept
		{
			switch (api)
			{
				case Config::GraphicsApi::D3D11:  return nri::GraphicsAPI::D3D11;
				case Config::GraphicsApi::D3D12:  return nri::GraphicsAPI::D3D12;
				case Config::GraphicsApi::Vulkan: return nri::GraphicsAPI::VK;
			}

			return nri::GraphicsAPI::NONE;
		}

		constexpr std::array FALLBACK_APIS{ nri::GraphicsAPI::D3D12, nri::GraphicsAPI::VK, nri::GraphicsAPI::D3D11 };

		[[nodiscard]] constexpr std::string_view api_name(nri::GraphicsAPI api) noexcept
		{
			switch (api)
			{
				case nri::GraphicsAPI::NONE:  return "NONE";
				case nri::GraphicsAPI::D3D11: return "D3D11";
				case nri::GraphicsAPI::D3D12: return "D3D12";
				case nri::GraphicsAPI::VK:    return "Vulkan";
				case nri::GraphicsAPI::WGPU:  return "WebGPU";
				case nri::GraphicsAPI::METAL: return "Metal";
				default:                      return "Unknown";
			}
		}

		[[nodiscard]] constexpr u32 align_up(u32 value, u32 alignment) noexcept
		{
			return alignment == 0 ? value : (value + alignment - 1) / alignment * alignment;
		}

		template <typename Bits>
		[[nodiscard]] constexpr bool has_bits(Bits value, Bits bits) noexcept
		{
			using Underlying = std::underlying_type_t<Bits>;
			return (static_cast<Underlying>(value) & static_cast<Underlying>(bits)) == static_cast<Underlying>(bits);
		}

		[[nodiscard]] constexpr bool is_linear_color_target(nri::Format format) noexcept
		{
			switch (format)
			{
				case nri::Format::RGBA8_SRGB:
				case nri::Format::BGRA8_SRGB:
				case nri::Format::RGBA16_SFLOAT:
				return true;
				default:
				return false;
			}
		}

		[[nodiscard]] u32 ceil_div(u32 value, u32 divisor) noexcept
		{
			return (value + divisor - 1) / divisor;
		}

		[[nodiscard]] bool debugger_attached() noexcept
		{
#if defined(_WIN32)
			return IsDebuggerPresent() != 0;
#elif defined(__linux__)
			std::FILE* status{ std::fopen("/proc/self/status", "r") };

			if (!status)
			{
				return false;
			}

			char line[128];
			int  tracer{ 0 };

			while (std::fgets(line, sizeof(line), status))
			{
				if (std::sscanf(line, "TracerPid: %d", &tracer) == 1)
				{
					break;
				}
			}

			std::fclose(status);
			return tracer != 0;
#else
			return false;
#endif
		}

		void NRI_CALL nri_abort_execution(void*)
		{
			Log::flush();

			if (debugger_attached())
			{
				RH_DEBUG_BREAK();
			}
		}

		void NRI_CALL nri_message_callback(nri::Message type, const char* file, u32 line, const char* message, void*)
		{
			switch (type)
			{
				case nri::Message::INFO:
				RH_LOG_DEBUG(Category::NRI, "{} ({}:{})", message, file, line);
				break;
				case nri::Message::WARNING:
				RH_LOG_WARN(Category::NRI, "{} ({}:{})", message, file, line);
				break;
				default:
				RH_LOG_ERROR(Category::NRI, "{} ({}:{})", message, file, line);
				break;
			}
		}
	}

	Renderer::Renderer(const SceneRendererDesc& desc)
		: m_desc{ desc }
	{}

	Renderer::~Renderer() noexcept
	{
		if (m_device)
		{
			(void)m_nri.DeviceWaitIdle(m_device.get());
		}
	}

	void Renderer::wait_idle() noexcept
	{
		if (m_device)
		{
			(void)m_nri.DeviceWaitIdle(m_device.get());
		}
	}

	Result<std::unique_ptr<Renderer>> Renderer::create(const SceneRendererDesc& desc)
	{
		if (!desc.window)
		{
			return make_error(ErrorCode::INVALID_ARGUMENT, "SceneRendererDesc::window is null");
		}

		std::unique_ptr<Renderer> renderer{ new Renderer{ desc } };
		RH_CHECK_QUIET(renderer->init());

		return renderer;
	}

	Status Renderer::init()
	{
		RH_CHECK_QUIET(create_device());
		RH_CHECK_QUIET(create_streamer());
		RH_CHECK_QUIET(create_swap_chain());
		RH_CHECK_QUIET(create_queued_frames());
		RH_CHECK_QUIET(create_pipeline_layout());
		RH_CHECK_QUIET(load_scene());
		RH_CHECK_QUIET(create_pipelines());
		RH_CHECK_QUIET(create_render_targets());
		RH_CHECK_QUIET(create_buffers());
		RH_CHECK_QUIET(allocate_memory());
		RH_CHECK_QUIET(create_descriptors());
		RH_CHECK_QUIET(create_descriptor_sets());
		RH_CHECK_QUIET(upload_data());
		RH_CHECK_QUIET(create_query_pool());

		m_scene->release_cpu_data();
		m_startTime = std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();

		RH_LOG_INFO(Category::Renderer, "scene renderer ready");
		return success();
	}

	// =========================================================================================
	// Device, interfaces, queue
	// =========================================================================================

	Status Renderer::create_device()
	{
		u32 adapterNum{};
		RH_CHECK_QUIET(nri_check(nri::nriEnumerateAdapters(nullptr, adapterNum), ErrorCode::NRI_ADAPTER_ENUMERATION_FAILED, "nriEnumerateAdapters"));

		if (adapterNum == 0)
		{
			return make_error(ErrorCode::NRI_ADAPTER_ENUMERATION_FAILED, "no GPU adapters found");
		}

		std::vector<nri::AdapterDesc> adapters(adapterNum);
		RH_CHECK_QUIET(nri_check(nri::nriEnumerateAdapters(adapters.data(), adapterNum), ErrorCode::NRI_ADAPTER_ENUMERATION_FAILED, "nriEnumerateAdapters"));

		const Config::RendererSettings& settings{ m_desc.settings };

		if (settings.adapter_index >= adapterNum)
		{
			return make_error_fmt(
				ErrorCode::INVALID_ARGUMENT,
				"renderer.adapter_index = {}, but only {} adapter(s) found",
				settings.adapter_index,
				adapterNum
			);
		}

		const nri::AdapterDesc& adapter{ adapters[settings.adapter_index] };
		nri::Device*            device{};

		const auto try_create{ [&](nri::GraphicsAPI candidate) -> Status
		{
			if (!(adapter.supportedGraphicsAPIs & candidate))
			{
				return make_error_fmt(ErrorCode::NRI_UNSUPPORTED_FEATURE, "adapter '{}' does not support {}", adapter.name, api_name(candidate));
			}

			const nri::DeviceCreationDesc deviceCreationDesc{
				.graphicsAPI = candidate,
				.adapterDesc = &adapter,
				.callbackInterface = { .MessageCallback = nri_message_callback, .AbortExecution = nri_abort_execution, .userArg = nullptr },
				.vkBindingOffsets = VK_BINDING_OFFSETS,
				.enableNRIValidation = settings.debug_nri,
				.enableGraphicsAPIValidation = settings.debug_api
			};

			return nri_check(nri::nriCreateDevice(deviceCreationDesc, device), ErrorCode::NRI_DEVICE_CREATION_FAILED, "nriCreateDevice");
		} };

		const nri::GraphicsAPI preferred{ to_nri(settings.api) };
		nri::GraphicsAPI       api{ preferred };
		Status                 created{ try_create(api) };

		for (const nri::GraphicsAPI fallback : FALLBACK_APIS)
		{
			if (created || !created.error().is(std::errc::not_supported))
			{
				break;
			}

			if (fallback == preferred)
			{
				continue;
			}

			RH_LOG_WARN(Category::Renderer, "{} unavailable ({:s}), trying {}", api_name(api), created.error(), api_name(fallback));

			api = fallback;
			created = try_create(api);
		}

		if (!created)
		{
			return created;
		}

		if (api != preferred)
		{
			RH_LOG_WARN(Category::Renderer, "renderer.api = {} could not be used, running on {}", api_name(preferred), api_name(api));
		}

		m_device.reset(device);

		RH_CHECK_QUIET(nri_check(nri::nriGetInterface(*m_device, NRI_INTERFACE(nri::CoreInterface), static_cast<nri::CoreInterface*>(&m_nri)), ErrorCode::NRI_GET_INTERFACE_FAILED, "CoreInterface"));
		RH_CHECK_QUIET(nri_check(nri::nriGetInterface(*m_device, NRI_INTERFACE(nri::HelperInterface), static_cast<nri::HelperInterface*>(&m_nri)), ErrorCode::NRI_GET_INTERFACE_FAILED, "HelperInterface"));
		RH_CHECK_QUIET(nri_check(nri::nriGetInterface(*m_device, NRI_INTERFACE(nri::StreamerInterface), static_cast<nri::StreamerInterface*>(&m_nri)), ErrorCode::NRI_GET_INTERFACE_FAILED, "StreamerInterface"));
		RH_CHECK_QUIET(nri_check(nri::nriGetInterface(*m_device, NRI_INTERFACE(nri::SwapChainInterface), static_cast<nri::SwapChainInterface*>(&m_nri)), ErrorCode::NRI_GET_INTERFACE_FAILED, "SwapChainInterface"));

		RH_CHECK_QUIET(nri_check(m_nri.GetQueue(*m_device, nri::QueueType::GRAPHICS, 0, m_graphicsQueue), ErrorCode::NRI_GET_QUEUE_FAILED, "graphics queue"));

		RH_LOG_INFO(
			Category::Renderer,
			"device: '{}' via {}, {} MiB VRAM, validation: api={} nri={}",
			adapter.name,
			api_name(api),
			adapter.videoMemorySize >> 20,
			settings.debug_api,
			settings.debug_nri
		);

		return success();
	}

	Status Renderer::create_streamer()
	{
		nri::StreamerDesc streamerDesc{
			.constantBufferMemoryLocation = nri::MemoryLocation::HOST_UPLOAD,
			.dynamicBufferMemoryLocation = nri::MemoryLocation::DEVICE_UPLOAD,
			.dynamicBufferDesc = { .usage = nri::BufferUsageBits::VERTEX | nri::BufferUsageBits::INDEX },
			.queuedFrameNum = queued_frame_num(),
			.hostDataCapacity = STREAMER_HOST_DATA_CAPACITY
		};

		return nri_check(m_nri.CreateStreamer(*m_device, streamerDesc, m_streamer.out(m_nri)), ErrorCode::NRI_STREAMER_CREATION_FAILED, "streamer");
	}

	// =========================================================================================
	// Swap chain + per-frame objects
	// =========================================================================================

	Status Renderer::create_swap_chain()
	{
		const DirectX::XMUINT2 extent{ m_desc.window->framebuffer_extent() };

		if (extent.x == 0 || extent.y == 0)
		{
			return make_error(ErrorCode::INVALID_WINDOW_EXTENT, "cannot create a swap chain for a minimised window");
		}

		if (extent.x > std::numeric_limits<nri::Dim_t>::max() || extent.y > std::numeric_limits<nri::Dim_t>::max())
		{
			return make_error_fmt(ErrorCode::INVALID_WINDOW_EXTENT, "framebuffer {}x{} exceeds NRI limits", extent.x, extent.y);
		}

		const NativeWindowHandles handles{ m_desc.window->native_handles() };

		nri::SwapChainDesc swapChainDesc{};

		switch (handles.platform)
		{
			case WindowPlatform::Win32:
			swapChainDesc.window.windows.hwnd = handles.win32_hwnd;
			break;
			case WindowPlatform::X11:
			swapChainDesc.window.x11 = { handles.x11_display, handles.x11_window };
			break;
			case WindowPlatform::Wayland:
			swapChainDesc.window.wayland = { handles.wayland_display, handles.wayland_surface };
			break;
			default:
			return make_error_fmt(ErrorCode::NRI_UNSUPPORTED_FEATURE, "no swap chain support for window platform {}", to_string(handles.platform));
		}

		swapChainDesc.queue = m_graphicsQueue;
		swapChainDesc.format = nri::SwapChainFormat::BT709_G22_10BIT;
		swapChainDesc.flags = (m_desc.vsync ? nri::SwapChainBits::VSYNC : nri::SwapChainBits::NONE) | nri::SwapChainBits::ALLOW_TEARING;
		swapChainDesc.width = static_cast<nri::Dim_t>(extent.x);
		swapChainDesc.height = static_cast<nri::Dim_t>(extent.y);
		swapChainDesc.textureNum = static_cast<u8>(queued_frame_num() + 1);
		swapChainDesc.queuedFrameNum = static_cast<u8>(queued_frame_num());

		RH_CHECK_QUIET(nri_check(m_nri.CreateSwapChain(*m_device, swapChainDesc, m_swapChain.out(m_nri)), ErrorCode::NRI_SWAP_CHAIN_CREATION_FAILED, "swap chain"));

		u32                        textureNum{};
		nri::Texture* const* const textures{ m_nri.GetSwapChainTextures(*m_swapChain, textureNum) };

		m_swapChainFormat = m_nri.GetTextureDesc(*textures[0]).format;
		m_swapChainTextures.resize(textureNum);

		for (u32 i{}; i < textureNum; ++i)
		{
			SwapChainTexture& entry{ m_swapChainTextures[i] };
			entry.texture = textures[i];
			entry.format = m_swapChainFormat;

			const nri::TextureViewDesc viewDesc{ .texture = textures[i], .type = nri::TextureView::COLOR_ATTACHMENT, .format = m_swapChainFormat };

			RH_CHECK_QUIET(nri_check(m_nri.CreateTextureView(viewDesc, entry.colorAttachment.out(m_nri)), ErrorCode::NRI_TEXTURE_VIEW_CREATION_FAILED, "swap chain color attachment"));
			RH_CHECK_QUIET(nri_check(m_nri.CreateFence(*m_device, { .initialValue = nri::SWAPCHAIN_SEMAPHORE }, entry.acquireSemaphore.out(m_nri)), ErrorCode::NRI_FENCE_CREATION_FAILED, "swap chain acquire semaphore"));
			RH_CHECK_QUIET(nri_check(m_nri.CreateFence(*m_device, { .initialValue = nri::SWAPCHAIN_SEMAPHORE }, entry.releaseSemaphore.out(m_nri)), ErrorCode::NRI_FENCE_CREATION_FAILED, "swap chain release semaphore"));
		}

		m_swapChainExtent = extent;

		RH_LOG_INFO(Category::Renderer, "swap chain {}x{}, {} textures, vsync={}", extent.x, extent.y, textureNum, m_desc.vsync);
		return success();
	}

	Status Renderer::recreate_swap_chain()
	{
		RH_CHECK_QUIET(nri_check(m_nri.DeviceWaitIdle(m_device.get()), ErrorCode::NRI_FAILURE, "wait idle before swap chain rebuild"));

		m_msaaColorAttachment.reset();
		m_depthAttachment.reset();
		m_shadingRateAttachment.reset();
		m_msaaColorTexture.reset();
		m_depthTexture.reset();
		m_shadingRateTexture.reset();
		m_renderTargetMemory.clear();
		m_swapChainTextures.clear();
		m_swapChain.reset();

		const nri::Format previousFormat{ m_swapChainFormat };

		RH_CHECK_QUIET(create_swap_chain());

		if (m_swapChainFormat != previousFormat)
		{
			RH_LOG_INFO(Category::Renderer, "swap chain format changed, rebuilding pipelines");
			RH_CHECK_QUIET(create_pipelines());
		}

		RH_CHECK_QUIET(create_render_targets());

		m_swapChainDirty = false;
		return success();
	}

	Status Renderer::create_queued_frames()
	{
		RH_CHECK_QUIET(nri_check(m_nri.CreateFence(*m_device, { .initialValue = 0 }, m_frameFence.out(m_nri)), ErrorCode::NRI_FENCE_CREATION_FAILED, "frame fence"));

		m_queuedFrames.resize(queued_frame_num());

		for (QueuedFrame& frame : m_queuedFrames)
		{
			RH_CHECK_QUIET(nri_check(m_nri.CreateCommandAllocator(*m_graphicsQueue, frame.allocator.out(m_nri)), ErrorCode::NRI_COMMAND_ALLOCATOR_CREATION_FAILED, "command allocator"));
			RH_CHECK_QUIET(nri_check(m_nri.CreateCommandBuffer(*frame.allocator, frame.commandBuffer.out(m_nri)), ErrorCode::NRI_COMMAND_BUFFER_CREATION_FAILED, "command buffer"));
		}

		return success();
	}

	// =========================================================================================
	// Pipelines
	// =========================================================================================

	Status Renderer::create_pipeline_layout()
	{
		const std::array<nri::DescriptorRangeDesc, 2> globalRanges{ {
			{ .baseRegisterIndex = 0, .descriptorNum = 1, .descriptorType = nri::DescriptorType::CONSTANT_BUFFER, .shaderStages = nri::StageBits::ALL },
			{ .baseRegisterIndex = 0, .descriptorNum = 1, .descriptorType = nri::DescriptorType::SAMPLER, .shaderStages = nri::StageBits::FRAGMENT_SHADER },
		} };

		const std::array<nri::DescriptorSetDesc, 1> sets{ {
			{ .registerSpace = GLOBAL_DESCRIPTOR_SET, .ranges = globalRanges.data(), .rangeNum = static_cast<u32>(std::size(globalRanges)) },
		} };

		nri::PipelineLayoutDesc layoutDesc{
			.descriptorSets = sets.data(),
			.descriptorSetNum = static_cast<u32>(std::size(sets)),
			.shaderStages = nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER
		};

		return nri_check(m_nri.CreatePipelineLayout(*m_device, layoutDesc, m_pipelineLayout.out(m_nri)), ErrorCode::NRI_PIPELINE_LAYOUT_CREATION_FAILED, "pipeline layout");
	}

	Status Renderer::create_pipelines()
	{
		const nri::DeviceDesc& deviceDesc{ m_nri.GetDeviceDesc(*m_device) };

		m_depthFormat = nri::GetSupportedDepthFormat(m_nri, *m_device, 24, true);

		if (m_depthFormat == nri::Format::UNKNOWN)
		{
			return make_error(ErrorCode::NRI_UNSUPPORTED_FEATURE, "no supported 24-bit depth-stencil format");
		}

		configure_msaa();

		std::vector<Assets::ShaderBinary> shaderCode{};
		shaderCode.reserve(4);

		RH_TRY_QUIET(const nri::ShaderDesc vertexShader, load_shader("Forward.vs.hlsl", shaderCode));
		RH_TRY_QUIET(const nri::ShaderDesc fragmentShader, load_shader("Forward.fs.hlsl", shaderCode));

		const Assets::MeshHeader& mesh{ m_scene->header() };

		const std::array<nri::VertexStreamDesc, 2> vertexStreams{ {
			{ .bindingSlot = 0, .stride = static_cast<u16>(mesh.position_stride) },
			{ .bindingSlot = 1, .stride = static_cast<u16>(mesh.attribute_stride) },
		} };

		std::vector<nri::VertexAttributeDesc> attributes{
			{ .d3d = { "POSITION", 0 }, .vk = { 0 }, .offset = 0, .format = nri::Format::RGBA16_UNORM, .streamIndex = 0 },
			{ .d3d = { "NORMAL", 0 },   .vk = { 1 }, .offset = 0, .format = nri::Format::RG16_SNORM,   .streamIndex = 1 },
			{ .d3d = { "TANGENT", 0 },  .vk = { 2 }, .offset = 4, .format = nri::Format::RG16_SNORM,   .streamIndex = 1 },
			{ .d3d = { "TEXCOORD", 0 }, .vk = { 3 }, .offset = 8, .format = nri::Format::RG16_UNORM,   .streamIndex = 1 },
		};

		if (m_scene->has_vertex_colors())
		{
			attributes.push_back({ .d3d = { "COLOR", 0 }, .vk = { 4 }, .offset = 12, .format = nri::Format::RGBA8_UNORM, .streamIndex = 1 });
		}

		nri::VertexInputDesc vertexInput{
			.attributes = attributes.data(),
			.attributeNum = static_cast<u8>(attributes.size()),
			.streams = vertexStreams.data(),
			.streamNum = static_cast<u8>(vertexStreams.size())
		};

		nri::MultisampleDesc multisample{
			.sampleMask = nri::ALL,
			.sampleNum = m_sampleNum,
			.sampleLocations = false
		};

		nri::ColorAttachmentDesc colorAttachment{
			.format = m_swapChainFormat,
			.colorWriteMask = nri::ColorWriteBits::RGBA
		};

		std::array<nri::ShaderDesc, 2> shaders{ vertexShader, fragmentShader };

		nri::GraphicsPipelineDesc pipelineDesc{
			.pipelineLayout = m_pipelineLayout.get(),
			.vertexInput = &vertexInput,
			.inputAssembly.topology = nri::Topology::TRIANGLE_LIST,
			.rasterization.fillMode = nri::FillMode::SOLID,
			.rasterization.cullMode = nri::CullMode::NONE,
			.rasterization.frontCounterClockwise = true,
			.rasterization.shadingRate = false,
			.multisample = &multisample,
			.outputMerger.colors = &colorAttachment,
			.outputMerger.colorNum = 1,
			.outputMerger.depthStencilFormat = m_depthFormat,
			.outputMerger.depth.write = true,
			.outputMerger.depth.compareOp = CLEAR_DEPTH == 1.0f ? nri::CompareOp::LESS : nri::CompareOp::GREATER,
			.shaders = shaders.data(),
			.shaderNum = static_cast<u32>(shaders.size())
		};

		return nri_check(
			m_nri.CreateGraphicsPipeline(*m_device, pipelineDesc, m_pipeline.out(m_nri)),
			ErrorCode::NRI_GRAPHICS_PIPELINE_CREATION_FAILED,
			"graphics pipeline"
		);
	}

	// =========================================================================================
	// Scene + resources
	// =========================================================================================

	Result<nri::ShaderDesc> Renderer::load_shader(std::string_view path, std::vector<Assets::ShaderBinary>& storage)
	{
		if (!m_desc.assets)
		{
			return make_error(ErrorCode::INVALID_ARGUMENT, "SceneRendererDesc::assets is null; shaders cannot be loaded");
		}

		Assets::ShaderRequest request{
			.path = std::string{ path },
			.target = shader_target(m_nri.GetDeviceDesc(*m_device).graphicsAPI),
			.vk_shifts = VK_SHIFTS,
			.debug_info = SHADER_DEBUG,
			.optimize = !SHADER_DEBUG,
		};

		if (m_scene->has_vertex_colors())
		{
			request.defines.push_back({ .name = "HAS_VERTEX_COLOR" });
		}

		RH_TRY_QUIET(Assets::ShaderBinary binary, m_desc.assets->load_shader(request));

		const Assets::ShaderBinary& stored{ storage.emplace_back(std::move(binary)) };

		return nri::ShaderDesc{
			.stage = to_nri(stored.stage),
			.bytecode = stored.bytecode.data(),
			.size = stored.bytecode.size(),
			.entryPointName = stored.entry_point.c_str()
		};
	}

	Status Renderer::load_scene()
	{
		auto scene{ SceneAsset::load(m_desc.assets, m_desc.scene_file) };

		if (!scene)
		{
			return std::unexpected(std::move(scene).error());
		}

		m_scene = std::move(*scene);
		return success();
	}

	void Renderer::configure_msaa()
	{
		const Config::RendererSettings& settings{ m_desc.settings };

		m_sampleNum = 1;
		m_resolveInPass = false;

		if (!settings.msaa)
		{
			RH_LOG_INFO(Category::Renderer, "MSAA off");
			return;
		}

		const nri::DeviceDesc& deviceDesc{ m_nri.GetDeviceDesc(*m_device) };

		m_resolveInPass = deviceDesc.graphicsAPI == nri::GraphicsAPI::VK;

		const nri::ResolveOpBits resolveOps{ m_resolveInPass ? deviceDesc.resolve.attachment.color : deviceDesc.resolve.command.color };

		if (!has_bits(resolveOps, nri::ResolveOpBits::AVERAGE))
		{
			RH_LOG_WARN(Category::Renderer, "MSAA disabled: the device cannot average-resolve color");
			return;
		}

		const nri::FormatSupportBits color{ m_nri.GetFormatSupport(*m_device, m_swapChainFormat) };
		const nri::FormatSupportBits depth{ m_nri.GetFormatSupport(*m_device, m_depthFormat) };

		if (!has_bits(color, nri::FormatSupportBits::MULTISAMPLE_RESOLVE))
		{
			RH_LOG_WARN(Category::Renderer, "MSAA disabled: the swap chain format cannot be a resolve target");
			return;
		}

		for (u32 samples{ settings.msaa_samples }; samples >= 2; samples /= 2)
		{
			const nri::FormatSupportBits required{ samples >= 8 ? nri::FormatSupportBits::MULTISAMPLE_8X
			                                     : samples == 4 ? nri::FormatSupportBits::MULTISAMPLE_4X
			                                                    : nri::FormatSupportBits::MULTISAMPLE_2X
			};

			if (has_bits(color, required) && has_bits(depth, required))
			{
				if (samples != settings.msaa_samples)
				{
					RH_LOG_WARN(Category::Renderer, "MSAA {}x is not supported here, using {}x", settings.msaa_samples, samples);
				}

				m_sampleNum = static_cast<nri::Sample_t>(samples);
				RH_LOG_INFO(Category::Renderer, "MSAA {}x, resolve {}", samples, m_resolveInPass ? "in pass" : "by command");
				return;
			}
		}

		RH_LOG_WARN(Category::Renderer, "MSAA disabled: no supported sample count for the color and depth formats");
	}

	Status Renderer::create_render_targets()
	{
		const DirectX::XMUINT2 extent{ m_swapChainExtent };

		{
			nri::TextureDesc textureDesc{
				.type = nri::TextureType::TEXTURE_2D,
				.usage = nri::TextureUsageBits::DEPTH_STENCIL_ATTACHMENT,
				.format = m_depthFormat,
				.width = static_cast<nri::Dim_t>(extent.x),
				.height = static_cast<nri::Dim_t>(extent.y),
				.mipNum = 1,
				.sampleNum = m_sampleNum
			};

			RH_CHECK_QUIET(nri_check(m_nri.CreateTexture(*m_device, textureDesc, m_depthTexture.out(m_nri)), ErrorCode::NRI_TEXTURE_CREATION_FAILED, "depth texture"));
		}

		if (m_sampleNum > 1)
		{
			nri::TextureDesc textureDesc{
				.type = nri::TextureType::TEXTURE_2D,
				.usage = nri::TextureUsageBits::COLOR_ATTACHMENT,
				.format = m_swapChainFormat,
				.width = static_cast<nri::Dim_t>(extent.x),
				.height = static_cast<nri::Dim_t>(extent.y),
				.mipNum = 1,
				.sampleNum = m_sampleNum,
				.optimizedClearValue = CLEAR_COLOR
			};

			RH_CHECK_QUIET(nri_check(m_nri.CreateTexture(*m_device, textureDesc, m_msaaColorTexture.out(m_nri)), ErrorCode::NRI_TEXTURE_CREATION_FAILED, "MSAA color texture"));
		}

		const nri::DeviceDesc& deviceDesc{ m_nri.GetDeviceDesc(*m_device) };

		if (deviceDesc.tiers.shadingRate >= 2)
		{
			const u32 tile{ deviceDesc.other.shadingRateAttachmentTileSize };
			m_shadingRateExtent = { ceil_div(extent.x, tile), ceil_div(extent.y, tile) };

			nri::TextureDesc textureDesc{
				.type = nri::TextureType::TEXTURE_2D,
				.usage = nri::TextureUsageBits::SHADING_RATE_ATTACHMENT,
				.format = nri::Format::R8_UINT,
				.width = static_cast<nri::Dim_t>(m_shadingRateExtent.x),
				.height = static_cast<nri::Dim_t>(m_shadingRateExtent.y),
				.mipNum = 1
			};

			RH_CHECK_QUIET(nri_check(m_nri.CreateTexture(*m_device, textureDesc, m_shadingRateTexture.out(m_nri)), ErrorCode::NRI_TEXTURE_CREATION_FAILED, "shading rate texture"));

			m_shadingRateData.resize(usize{ m_shadingRateExtent.x } * m_shadingRateExtent.y);

			for (u32 y{}; y < m_shadingRateExtent.y; ++y)
			{
				for (u32 x{}; x < m_shadingRateExtent.x; ++x)
				{
					m_shadingRateData[usize{ y } * m_shadingRateExtent.x + x] = x < m_shadingRateExtent.x / 2 ? shading_rate(0, 0) : shading_rate(2, 2);
				}
			}
		}

		std::vector<nri::Texture*> textures{ m_depthTexture.get() };

		if (m_shadingRateTexture)
		{
			textures.push_back(m_shadingRateTexture.get());
		}

		if (m_msaaColorTexture)
		{
			textures.push_back(m_msaaColorTexture.get());
		}

		RH_CHECK_QUIET(allocate_and_bind(m_renderTargetMemory, nri::MemoryLocation::DEVICE, {}, textures, "render target memory"));

		{
			const nri::TextureViewDesc viewDesc{ .texture = m_depthTexture.get(), .type = nri::TextureView::DEPTH_STENCIL_ATTACHMENT, .format = m_depthFormat };
			RH_CHECK_QUIET(nri_check(m_nri.CreateTextureView(viewDesc, m_depthAttachment.out(m_nri)), ErrorCode::NRI_TEXTURE_VIEW_CREATION_FAILED, "depth attachment"));
		}

		if (m_msaaColorTexture)
		{
			const nri::TextureViewDesc viewDesc{ .texture = m_msaaColorTexture.get(), .type = nri::TextureView::COLOR_ATTACHMENT, .format = m_swapChainFormat };
			RH_CHECK_QUIET(nri_check(m_nri.CreateTextureView(viewDesc, m_msaaColorAttachment.out(m_nri)), ErrorCode::NRI_TEXTURE_VIEW_CREATION_FAILED, "MSAA color attachment"));
		}

		if (m_shadingRateTexture)
		{
			const nri::TextureViewDesc viewDesc{ .texture = m_shadingRateTexture.get(), .type = nri::TextureView::SHADING_RATE_ATTACHMENT, .format = nri::Format::R8_UINT };
			RH_CHECK_QUIET(nri_check(m_nri.CreateTextureView(viewDesc, m_shadingRateAttachment.out(m_nri)), ErrorCode::NRI_TEXTURE_VIEW_CREATION_FAILED, "shading rate attachment"));
		}

		std::vector<nri::TextureUploadDesc> textureUploads{};

		textureUploads.push_back({
			.subresources = nullptr,
			.texture = m_depthTexture.get(),
			.after = { nri::AccessBits::DEPTH_STENCIL_ATTACHMENT_WRITE, nri::Layout::DEPTH_STENCIL_ATTACHMENT },
			}
		);

		if (m_msaaColorTexture)
		{
			textureUploads.push_back({
				.subresources = nullptr,
				.texture = m_msaaColorTexture.get(),
				.after = { nri::AccessBits::COLOR_ATTACHMENT_WRITE, nri::Layout::COLOR_ATTACHMENT },
				}
			);
		}

		nri::TextureSubresourceUploadDesc shadingRate{};

		if (m_shadingRateTexture)
		{
			shadingRate.slices = m_shadingRateData.data();
			shadingRate.sliceNum = 1;
			shadingRate.rowPitch = m_shadingRateExtent.x;
			shadingRate.slicePitch = m_shadingRateExtent.x * m_shadingRateExtent.y;

			textureUploads.push_back({
				.subresources = &shadingRate,
				.texture = m_shadingRateTexture.get(),
				.after = { nri::AccessBits::SHADING_RATE_ATTACHMENT, nri::Layout::SHADING_RATE_ATTACHMENT },
				}
			);
		}

		RH_CHECK_QUIET(nri_check(
			m_nri.UploadData(*m_graphicsQueue, textureUploads.data(), static_cast<u32>(textureUploads.size()), nullptr, 0),
			ErrorCode::NRI_DATA_UPLOAD_FAILED,
			"render target upload"
		));

		m_shadingRateData.clear();
		m_shadingRateData.shrink_to_fit();

		return success();
	}

	Status Renderer::create_buffers()
	{
		const nri::DeviceDesc& deviceDesc{ m_nri.GetDeviceDesc(*m_device) };

		m_constantBufferStride = align_up(static_cast<u32>(sizeof(GlobalConstantBufferLayout)), deviceDesc.memoryAlignment.constantBufferOffset);

		const auto create{ [&](BufferHandle& buffer, u64 size, nri::BufferUsageBits usage, std::string_view		)
		{
			nri::BufferDesc bufferDesc{
				.size = size,
				.usage = usage
			};

			return nri_check(m_nri.CreateBuffer(*m_device, bufferDesc, buffer.out(m_nri)), ErrorCode::NRI_BUFFER_CREATION_FAILED, "buffer");
		} };

		RH_CHECK_QUIET(create(m_constantBuffer, u64{ m_constantBufferStride } * queued_frame_num(), nri::BufferUsageBits::CONSTANT, "constant buffer"));
		RH_CHECK_QUIET(create(m_readbackBuffer, sizeof(nri::PipelineStatisticsDesc), nri::BufferUsageBits::NONE, "readback buffer"));
		RH_CHECK_QUIET(create(m_indexBuffer, m_scene->index_bytes().size(), nri::BufferUsageBits::INDEX, "index buffer"));
		RH_CHECK_QUIET(create(m_positionBuffer, m_scene->position_bytes().size(), nri::BufferUsageBits::VERTEX, "position buffer"));
		RH_CHECK_QUIET(create(m_attributeBuffer, m_scene->attribute_bytes().size(), nri::BufferUsageBits::VERTEX, "attribute buffer"));

		return success();
	}

	Status Renderer::allocate_and_bind(
		std::vector<MemoryHandle>&     memory,
		nri::MemoryLocation            location,
		std::span<nri::Buffer* const>  buffers,
		std::span<nri::Texture* const> textures,
		std::string_view               what
	)
	{
		nri::ResourceGroupDesc groupDesc{
			.memoryLocation = location,
			.textures = textures.data(),
			.textureNum = static_cast<u32>(textures.size()),
			.buffers = buffers.data(),
			.bufferNum = static_cast<u32>(buffers.size()),
		};

		const u32 allocationNum{ m_nri.CalculateAllocationNumber(*m_device, groupDesc) };

		std::vector<nri::Memory*> allocations(allocationNum, nullptr);
		const nri::Result         result{ m_nri.AllocateAndBindMemory(*m_device, groupDesc, allocations.data()) };

		for (nri::Memory* allocation : allocations)
		{
			if (allocation)
			{
				memory.emplace_back().out(m_nri) = allocation;
			}
		}

		return nri_check(result, ErrorCode::NRI_MEMORY_ALLOCATION_FAILED, what);
	}

	Status Renderer::allocate_memory()
	{
		std::array<nri::Buffer* const, 1> constantBuffers{ m_constantBuffer.get() };
		std::array<nri::Buffer* const, 1> readbackBuffers{ m_readbackBuffer.get() };
		std::array<nri::Buffer* const, 3> geometryBuffers{ m_indexBuffer.get(), m_positionBuffer.get(), m_attributeBuffer.get() };

		RH_CHECK_QUIET(allocate_and_bind(m_memory, nri::MemoryLocation::DEVICE_UPLOAD, constantBuffers, {}, "constant buffer memory"));
		RH_CHECK_QUIET(allocate_and_bind(m_memory, nri::MemoryLocation::HOST_READBACK, readbackBuffers, {}, "readback buffer memory"));
		RH_CHECK_QUIET(allocate_and_bind(m_memory, nri::MemoryLocation::DEVICE, geometryBuffers, {}, "geometry memory"));

		return success();
	}

	// =========================================================================================
	// Descriptors
	// =========================================================================================

	Status Renderer::create_descriptors()
	{
		{
			nri::SamplerDesc samplerDesc{
				.filters = { nri::Filter::LINEAR, nri::Filter::LINEAR, nri::Filter::LINEAR },
				.anisotropy = 8,
				.mipMax = 16.0f,
				.addressModes = { nri::AddressMode::REPEAT, nri::AddressMode::REPEAT },
			};

			RH_CHECK_QUIET(nri_check(m_nri.CreateSampler(*m_device, samplerDesc, m_sampler.out(m_nri)), ErrorCode::NRI_SAMPLER_CREATION_FAILED, "anisotropic sampler"));
		}

		m_constantBufferViews.resize(queued_frame_num());

		for (u32 i{}; i < queued_frame_num(); ++i)
		{
			const u32 offset{ i * m_constantBufferStride };
			m_queuedFrames[i].constantBufferOffset = offset;

			nri::BufferViewDesc viewDesc{
				.buffer = m_constantBuffer.get(),
				.type = nri::BufferView::CONSTANT_BUFFER,
				.offset = offset,
				.size = m_constantBufferStride
			};

			RH_CHECK_QUIET(nri_check(m_nri.CreateBufferView(viewDesc, m_constantBufferViews[i].out(m_nri)), ErrorCode::NRI_BUFFER_VIEW_CREATION_FAILED, "constant buffer view"));
		}

		return success();
	}

	Status Renderer::create_descriptor_sets()
	{
		const u32 frameNum{ queued_frame_num() };

		{
			nri::DescriptorPoolDesc poolDesc{
				.descriptorSetMaxNum = frameNum,
				.samplerMaxNum = frameNum,
				.constantBufferMaxNum = frameNum
			};

			RH_CHECK_QUIET(nri_check(m_nri.CreateDescriptorPool(*m_device, poolDesc, m_descriptorPool.out(m_nri)), ErrorCode::NRI_DESCRIPTOR_POOL_CREATION_FAILED, "descriptor pool"));
		}

		m_globalSets.resize(frameNum);
		RH_CHECK_QUIET(nri_check(
			m_nri.AllocateDescriptorSets(*m_descriptorPool, *m_pipelineLayout, GLOBAL_DESCRIPTOR_SET, m_globalSets.data(), frameNum, 0),
			ErrorCode::NRI_DESCRIPTOR_SET_ALLOCATION_FAILED,
			"global descriptor sets"
		));

		nri::Descriptor* const sampler{ m_sampler.get() };

		for (u32 i{}; i < frameNum; ++i)
		{
			nri::Descriptor* const constantBufferView{ m_constantBufferViews[i].get() };

			std::array<const nri::UpdateDescriptorRangeDesc, 2> updates{ {
				{ m_globalSets[i], 0, 0, &constantBufferView, 1 },
				{ m_globalSets[i], 1, 0, &sampler, 1 },
			} };

			m_nri.UpdateDescriptorRanges(updates.data(), static_cast<u32>(std::size(updates)));
		}

		return success();
	}

	// =========================================================================================
	// Upload + queries
	// =========================================================================================

	Status Renderer::upload_data()
	{
		std::array<const nri::BufferUploadDesc, 3> bufferUploads{ {
			{ m_scene->position_bytes().data(), m_positionBuffer.get(), { nri::AccessBits::VERTEX_BUFFER } },
			{ m_scene->attribute_bytes().data(), m_attributeBuffer.get(), { nri::AccessBits::VERTEX_BUFFER } },
			{ m_scene->index_bytes().data(), m_indexBuffer.get(), { nri::AccessBits::INDEX_BUFFER } },
		} };

		RH_CHECK_QUIET(nri_check(
			m_nri.UploadData(*m_graphicsQueue, nullptr, 0, bufferUploads.data(), static_cast<u32>(std::size(bufferUploads))),
			ErrorCode::NRI_DATA_UPLOAD_FAILED,
			"scene upload"
		));

		return success();
	}

	Status Renderer::create_query_pool()
	{
		if (!m_nri.GetDeviceDesc(*m_device).features.pipelineStatistics)
		{
			RH_LOG_INFO(Category::Renderer, "pipeline statistics not supported, stats overlay disabled");
			return success();
		}

		nri::QueryPoolDesc queryPoolDesc{
			.queryType = nri::QueryType::PIPELINE_STATISTICS,
			.capacity = queued_frame_num()
		};

		return nri_check(m_nri.CreateQueryPool(*m_device, queryPoolDesc, m_queryPool.out(m_nri)), ErrorCode::NRI_QUERY_POOL_CREATION_FAILED, "pipeline statistics query pool");
	}

	// =========================================================================================
	// Frame
	// =========================================================================================

	Status Renderer::update_constants(const nri::TextureDesc& backBuffer, u32 frameSlot)
	{
		using namespace DirectX;

		const Assets::MeshHeader& mesh{ m_scene->header() };

		const f64 now{ std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count() };
		const f32 angle{ static_cast<f32>((now - m_startTime) * 0.4) };

		const XMVECTOR center{ XMVectorSetW(XMLoadFloat4(&mesh.bounding_sphere), 1.0f) };
		const f32      radius{ std::max(mesh.bounding_sphere.w, 1e-3f) };
		const f32      distance{ radius * 2.6f };

		const XMVECTOR eye{ XMVectorAdd(center, XMVectorSet(std::sin(angle) * distance, distance * 0.35f, -std::cos(angle) * distance, 0.0f)) };
		const XMMATRIX view{ XMMatrixLookAtLH(eye, center, g_XMIdentityR1) };

		const f32      aspect{ static_cast<f32>(backBuffer.width) / static_cast<f32>(std::max<u32>(backBuffer.height, 1)) };
		const f32      nearZ{ std::max(radius * 0.01f, 0.001f) };
		const f32      farZ{ distance + radius * 4.0f };
		const XMMATRIX projection{ CLEAR_DEPTH == 0.0f ? XMMatrixPerspectiveFovLH(XMConvertToRadians(55.0f), aspect, farZ, nearZ)
		                                              : XMMatrixPerspectiveFovLH(XMConvertToRadians(55.0f), aspect, nearZ, farZ) };

		GlobalConstantBufferLayout constants{};
		XMStoreFloat4x4(&constants.gWorldToClip, XMMatrixMultiply(view, projection));
		XMStoreFloat4(&constants.gCameraPos, eye);
		XMStoreFloat4(&constants.gPositionScale, XMLoadFloat3(&mesh.position_scale));
		XMStoreFloat4(&constants.gPositionOffset, XMLoadFloat3(&mesh.position_offset));
		constants.gUvScaleOffset = { mesh.uv_scale.x, mesh.uv_scale.y, mesh.uv_offset.x, mesh.uv_offset.y };
		XMStoreFloat4(&constants.gLightDirection, XMVector3Normalize(XMVectorSet(0.4f, 0.8f, -0.45f, 0.0f)));

		const u32 offset{ m_queuedFrames[frameSlot].constantBufferOffset };
		void*     mapped{ m_nri.MapBuffer(*m_constantBuffer, offset, sizeof(constants)) };

		if (!mapped)
		{
			return make_error(ErrorCode::NRI_FAILURE, "cannot map the constant buffer");
		}

		std::memcpy(mapped, &constants, sizeof(constants));
		m_nri.UnmapBuffer(*m_constantBuffer);
		return success();
	}

	Status Renderer::render()
	{
		const DirectX::XMUINT2 extent{ m_desc.window->framebuffer_extent() };

		if (extent.x == 0 || extent.y == 0)
		{
			return success();
		}

		if (m_swapChainDirty || extent.x != m_swapChainExtent.x || extent.y != m_swapChainExtent.y)
		{
			RH_CHECK_QUIET(recreate_swap_chain());
		}

		const u32    frameNum{ queued_frame_num() };
		QueuedFrame& frame{ m_queuedFrames[m_frameIndex % frameNum] };

		m_nri.Wait(*m_frameFence, m_frameIndex >= frameNum ? 1 + m_frameIndex - frameNum : 0);
		m_nri.ResetCommandAllocator(*frame.allocator);

		nri::Fence* const acquireSemaphore{ m_swapChainTextures[m_frameIndex % m_swapChainTextures.size()].acquireSemaphore.get() };

		u32               textureIndex{};
		const nri::Result acquired{ m_nri.AcquireNextTexture(*m_swapChain, *acquireSemaphore, textureIndex) };

		if (acquired == nri::Result::OUT_OF_DATE)
		{
			m_swapChainDirty = true;
			return success();
		}

		RH_CHECK_QUIET(nri_check(acquired, ErrorCode::NRI_FAILURE, "acquire swap chain texture"));

		const SwapChainTexture&  backBuffer{ m_swapChainTextures[textureIndex] };
		const nri::TextureDesc&  backBufferDesc{ m_nri.GetTextureDesc(*backBuffer.texture) };
		nri::CommandBuffer&      cmd{ *frame.commandBuffer };

		RH_CHECK_QUIET(nri_check(m_nri.BeginCommandBuffer(cmd, nullptr), ErrorCode::NRI_FAILURE, "begin command buffer"));
		{
			const bool msaa{ m_sampleNum > 1 };
			const bool resolveInPass{ msaa && m_resolveInPass };
			const bool resolveCommand{ msaa && !m_resolveInPass };

			nri::AccessLayoutStage backBufferState{ nri::AccessBits::COLOR_ATTACHMENT_WRITE, nri::Layout::COLOR_ATTACHMENT, nri::StageBits::COLOR_ATTACHMENT };

			if (resolveInPass)
			{
				backBufferState = { nri::AccessBits::RESOLVE_ATTACHMENT_DESTINATION, nri::Layout::COLOR_ATTACHMENT, nri::StageBits::RESOLVE_ATTACHMENT };
			}
			else if (resolveCommand)
			{
				backBufferState = { nri::AccessBits::RESOLVE_DESTINATION, nri::Layout::RESOLVE_DESTINATION, nri::StageBits::RESOLVE };
			}

			const nri::TextureBarrierDesc toColor{ .texture = backBuffer.texture, .after = backBufferState };

			constexpr nri::AccessLayoutStage MSAA_STATE{
				nri::AccessBits::COLOR_ATTACHMENT_WRITE | nri::AccessBits::RESOLVE_ATTACHMENT_SOURCE,
				nri::Layout::COLOR_ATTACHMENT,
				nri::StageBits::COLOR_ATTACHMENT | nri::StageBits::RESOLVE_ATTACHMENT
			};

			const std::array<nri::TextureBarrierDesc, 2> barriers{ {
				toColor,
				{ .texture = m_msaaColorTexture.get(), .before = MSAA_STATE, .after = MSAA_STATE },
			} };

			const nri::BarrierDesc barrier{ .textures = barriers.data(), .textureNum = msaa ? 2u : 1u };
			m_nri.CmdBarrier(cmd, barrier);

			nri::AttachmentDesc color{
				.descriptor = msaa ? m_msaaColorAttachment.get() : backBuffer.colorAttachment.get(),
				.clearValue = CLEAR_COLOR,
				.loadOp = nri::LoadOp::CLEAR,
				.storeOp = resolveInPass ? nri::StoreOp::DISCARD : nri::StoreOp::STORE,
				.resolveOp = nri::ResolveOp::AVERAGE,
				.resolveDst = resolveInPass ? backBuffer.colorAttachment.get() : nullptr
			};

			nri::RenderingDesc rendering{
				.colors = &color,
				.colorNum = 1,
				.depth.descriptor = m_depthAttachment.get(),
				.depth.loadOp = nri::LoadOp::CLEAR,
				.depth.storeOp = nri::StoreOp::DISCARD,
				.depth.clearValue.depthStencil.depth = CLEAR_DEPTH
			};

			m_nri.CmdBeginRendering(cmd, rendering);
			{
				const nri::Viewport viewport{ 0.0f, 0.0f, static_cast<f32>(backBufferDesc.width), static_cast<f32>(backBufferDesc.height), 0.0f, 1.0f };
				const nri::Rect     scissor{ 0, 0, backBufferDesc.width, backBufferDesc.height };
				m_nri.CmdSetViewports(cmd, &viewport, 1);
				m_nri.CmdSetScissors(cmd, &scissor, 1);

				const u32 frameSlot{ static_cast<u32>(m_frameIndex % frameNum) };
				RH_CHECK_QUIET(update_constants(backBufferDesc, frameSlot));

				m_nri.CmdSetDescriptorPool(cmd, *m_descriptorPool);
				m_nri.CmdSetPipelineLayout(cmd, nri::BindPoint::GRAPHICS, *m_pipelineLayout);
				m_nri.CmdSetPipeline(cmd, *m_pipeline);
				m_nri.CmdSetDescriptorSet(cmd, { .setIndex = GLOBAL_DESCRIPTOR_SET, .descriptorSet = m_globalSets[frameSlot], .bindPoint = nri::BindPoint::GRAPHICS });

				const Assets::MeshHeader& mesh{ m_scene->header() };
				const std::array<nri::VertexBufferDesc, 2> vertexBuffers{ {
					{ .buffer = m_positionBuffer.get(), .offset = 0, .stride = mesh.position_stride },
					{ .buffer = m_attributeBuffer.get(), .offset = 0, .stride = mesh.attribute_stride },
				} };
				m_nri.CmdSetVertexBuffers(cmd, 0, vertexBuffers.data(), static_cast<u32>(vertexBuffers.size()));
				m_nri.CmdSetIndexBuffer(cmd, *m_indexBuffer, 0, m_scene->index_type());

				for (const Assets::MeshSubmesh& submesh : m_scene->mesh().submeshes)
				{
					const Assets::MeshLod& lod{ submesh.lods[0] };
					m_nri.CmdDrawIndexed(cmd, { .indexNum = lod.index_count, .instanceNum = 1, .baseIndex = lod.index_offset });
				}
			}
			m_nri.CmdEndRendering(cmd);

			if (resolveCommand)
			{
				constexpr nri::AccessLayoutStage RESOLVE_SOURCE_STATE{ nri::AccessBits::RESOLVE_SOURCE, nri::Layout::RESOLVE_SOURCE, nri::StageBits::RESOLVE };

				const nri::TextureBarrierDesc toSource{ .texture = m_msaaColorTexture.get(), .before = MSAA_STATE, .after = RESOLVE_SOURCE_STATE };
				m_nri.CmdBarrier(cmd, { .textures = &toSource, .textureNum = 1 });

				m_nri.CmdResolveTexture(cmd, *backBuffer.texture, nullptr, *m_msaaColorTexture, nullptr, nri::ResolveOp::AVERAGE);

				const nri::TextureBarrierDesc toAttachment{ .texture = m_msaaColorTexture.get(), .before = RESOLVE_SOURCE_STATE, .after = MSAA_STATE };
				m_nri.CmdBarrier(cmd, { .textures = &toAttachment, .textureNum = 1 });
			}

			nri::AccessLayoutStage backBufferCurrent{ toColor.after };

			if (m_overlay)
			{
				const OverlayContext overlay{
					.nri = m_nri,
					.command_buffer = cmd,
					.streamer = *m_streamer,
					.attachment_format = m_swapChainFormat,
					.linear_color = is_linear_color_target(m_swapChainFormat),
				};

				m_overlay->record_copies(overlay);

				constexpr nri::AccessLayoutStage COLOR_STATE{ nri::AccessBits::COLOR_ATTACHMENT_WRITE, nri::Layout::COLOR_ATTACHMENT, nri::StageBits::COLOR_ATTACHMENT };

				const nri::TextureBarrierDesc toOverlay{ .texture = backBuffer.texture, .before = backBufferCurrent, .after = COLOR_STATE };
				m_nri.CmdBarrier(cmd, { .textures = &toOverlay, .textureNum = 1 });
				backBufferCurrent = COLOR_STATE;

				const nri::AttachmentDesc overlayColor{
					.descriptor = backBuffer.colorAttachment.get(),
					.loadOp = nri::LoadOp::LOAD,
					.storeOp = nri::StoreOp::STORE
				};

				m_nri.CmdBeginRendering(cmd, { .colors = &overlayColor, .colorNum = 1 });
				m_overlay->record_draws(overlay);
				m_nri.CmdEndRendering(cmd);
			}

			nri::TextureBarrierDesc toPresent{ toColor };
			toPresent.before = backBufferCurrent;
			toPresent.after = { nri::AccessBits::NONE, nri::Layout::PRESENT, nri::StageBits::NONE };

			const nri::BarrierDesc presentBarrier{ .textures = &toPresent, .textureNum = 1 };
			m_nri.CmdBarrier(cmd, presentBarrier);
		}
		RH_CHECK_QUIET(nri_check(m_nri.EndCommandBuffer(cmd), ErrorCode::NRI_FAILURE, "end command buffer"));

		nri::Fence* const releaseSemaphore{ backBuffer.releaseSemaphore.get() };

		const nri::FenceSubmitDesc textureAcquired{ .fence = acquireSemaphore, .stages = nri::StageBits::COLOR_ATTACHMENT | nri::StageBits::RESOLVE_ATTACHMENT };
		std::array<const nri::FenceSubmitDesc, 2> signalFences{ {
			{ .fence = releaseSemaphore },
			{ .fence = m_frameFence.get(), .value = 1 + m_frameIndex },
		} };

		std::array<nri::CommandBuffer* const, 1> commandBuffers{ &cmd };

		nri::QueueSubmitDesc submit{
			.waitFences = &textureAcquired,
			.waitFenceNum = 1,
			.commandBuffers = commandBuffers.data(),
			.commandBufferNum = 1,
			.signalFences = signalFences.data(),
			.signalFenceNum = static_cast<u32>(std::size(signalFences))
		};

		RH_CHECK_QUIET(nri_check(m_nri.QueueSubmit(*m_graphicsQueue, submit), ErrorCode::NRI_FAILURE, "queue submit"));

		m_nri.EndStreamerFrame(*m_streamer);

		const nri::Result presented{ m_nri.QueuePresent(*m_swapChain, *releaseSemaphore, 1 + m_frameIndex) };

		++m_frameIndex;

		if (presented == nri::Result::OUT_OF_DATE)
		{
			m_swapChainDirty = true;
			return success();
		}

		return nri_check(presented, ErrorCode::NRI_FAILURE, "present");
	}
}
