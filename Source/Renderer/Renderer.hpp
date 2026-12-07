#pragma once
#include "NRI.hpp"
#include "Scene.hpp"

#include <Types.hpp>
#include <Config.hpp>

#include <Window.hpp>

#include <AssetSystem.hpp>

#include <DirectXMath.h>
#include <DirectXCollision.h>

#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Rhapsody::Renderer
{
	using namespace NRI;
	struct SceneRendererDesc
	{
		Config::RendererSettings settings{};
		const Window*			 window{};
		bool                     vsync{};
		std::string              scene_file{};
		Assets::AssetSystem*     assets{};
	};

	struct OverlayContext
	{
		const NRIInterface& nri;
		nri::CommandBuffer& command_buffer;
		nri::Streamer&      streamer;
		nri::Format         attachment_format{ nri::Format::UNKNOWN };
		bool                linear_color{};
	};

	class IRenderOverlay
	{
	public:
		virtual ~IRenderOverlay() = default;

		virtual void record_copies(const OverlayContext& context) = 0;

		virtual void record_draws(const OverlayContext& context) = 0;
	};

	class Renderer
	{
	public:
		~Renderer() noexcept;

		Renderer(const Renderer&) = delete;
		Renderer& operator=(const Renderer&) = delete;
		Renderer(Renderer&&) = delete;
		Renderer& operator=(Renderer&&) = delete;

	public:
		[[nodiscard]] static Result<std::unique_ptr<Renderer>> create(const SceneRendererDesc& desc);

		[[nodiscard]] const SceneAsset& scene() const noexcept
		{
			return *m_scene;
		}

		[[nodiscard]] Status render();

		void set_overlay(IRenderOverlay* overlay) noexcept
		{
			m_overlay = overlay;
		}

		[[nodiscard]] nri::Device& device() const noexcept
		{
			return *m_device;
		}

		[[nodiscard]] const NRIInterface& nri_interface() const noexcept
		{
			return m_nri;
		}

		[[nodiscard]] u32 frames_in_flight() const noexcept
		{
			return queued_frame_num();
		}

		void wait_idle() noexcept;

	private:
		explicit Renderer(const SceneRendererDesc& desc);

		[[nodiscard]] Status init();

		[[nodiscard]] Status create_device();
		[[nodiscard]] Status create_streamer();
		[[nodiscard]] Status create_swap_chain();
		[[nodiscard]] Status recreate_swap_chain();
		[[nodiscard]] Status create_queued_frames();
		[[nodiscard]] Status create_pipeline_layout();
		[[nodiscard]] Status create_pipelines();
		void                 configure_msaa();

		[[nodiscard]] Status load_scene();
		[[nodiscard]] Status create_render_targets();
		[[nodiscard]] Status create_buffers();
		[[nodiscard]] Status allocate_memory();
		[[nodiscard]] Status create_descriptors();
		[[nodiscard]] Status create_descriptor_sets();
		[[nodiscard]] Status upload_data();
		[[nodiscard]] Status create_query_pool();

		[[nodiscard]] Result<nri::ShaderDesc> load_shader(std::string_view path, std::vector<Assets::ShaderBinary>& storage);
		[[nodiscard]] Status update_constants(const nri::TextureDesc& backBuffer, u32 frameSlot);

		[[nodiscard]] Status allocate_and_bind(
			std::vector<MemoryHandle>&     memory,
			nri::MemoryLocation            location,
			std::span<nri::Buffer* const>  buffers,
			std::span<nri::Texture* const> textures,
			std::string_view               what
		);

		[[nodiscard]] u32 queued_frame_num() const noexcept
		{
			return m_desc.settings.frames_in_flight;
		}

		struct QueuedFrame
		{
			CommandAllocatorHandle allocator{};
			CommandBufferHandle    commandBuffer{};
			u32                    constantBufferOffset{};
		};

		struct SwapChainTexture
		{
			nri::Texture* texture{};
			DescriptorHandle colorAttachment{};
			FenceHandle      acquireSemaphore{};
			FenceHandle      releaseSemaphore{};
			nri::Format      format{ nri::Format::UNKNOWN };
		};

		SceneRendererDesc m_desc{};

		NRIInterface m_nri{};
		DeviceHandle m_device{};
		nri::Queue* m_graphicsQueue{};

		std::vector<MemoryHandle> m_memory{};
		std::vector<MemoryHandle> m_renderTargetMemory{};

		StreamerHandle                m_streamer{};
		FenceHandle                   m_frameFence{};
		SwapChainHandle               m_swapChain{};
		std::vector<SwapChainTexture> m_swapChainTextures{};
		std::vector<QueuedFrame>      m_queuedFrames{};

		PipelineLayoutHandle m_pipelineLayout{};
		PipelineHandle       m_pipeline{};
		QueryPoolHandle      m_queryPool{};

		TextureHandle              m_depthTexture{};
		TextureHandle              m_msaaColorTexture{};
		TextureHandle              m_shadingRateTexture{};
		BufferHandle               m_constantBuffer{};
		BufferHandle               m_readbackBuffer{};
		BufferHandle               m_indexBuffer{};
		BufferHandle               m_positionBuffer{};   // vertex stream 0
		BufferHandle               m_attributeBuffer{};  // vertex stream 1

		std::vector<DescriptorHandle> m_constantBufferViews{};
		DescriptorHandle              m_sampler{};
		DescriptorHandle              m_depthAttachment{};
		DescriptorHandle              m_msaaColorAttachment{};
		DescriptorHandle              m_shadingRateAttachment{};

		DescriptorPoolHandle             m_descriptorPool{};
		std::vector<nri::DescriptorSet*> m_globalSets{};

		nri::Format      m_depthFormat{ nri::Format::UNKNOWN };
		nri::Format      m_swapChainFormat{ nri::Format::UNKNOWN };
		DirectX::XMUINT2 m_swapChainExtent{};
		bool             m_swapChainDirty{};
		nri::Sample_t    m_sampleNum{ 1 };
		bool             m_resolveInPass{};
		u32              m_constantBufferStride{};
		DirectX::XMUINT2 m_shadingRateExtent{};
		std::vector<u8>  m_shadingRateData{};
		u64              m_frameIndex{};
		f64              m_startTime{};

		std::unique_ptr<SceneAsset> m_scene{};

		IRenderOverlay* m_overlay{};
	};
}
