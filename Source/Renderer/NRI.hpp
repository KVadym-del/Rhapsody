#pragma once

#include <Expected.hpp>

#include <NRI.h>
#include <Extensions/NRIDescriptorHeap.h>
#include <Extensions/NRIDeviceCreation.h>
#include <Extensions/NRIHelper.h>
#include <Extensions/NRIImgui.h>
#include <Extensions/NRILowLatency.h>
#include <Extensions/NRIMeshShader.h>
#include <Extensions/NRIRayTracing.h>
#include <Extensions/NRIStreamer.h>
#include <Extensions/NRISwapChain.h>
#include <Extensions/NRIUpscaler.h>

#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace Rhapsody::NRI
{

	struct NRIInterface
		: public nri::CoreInterface,
		public nri::DescriptorHeapInterface,
		public nri::HelperInterface,
		public nri::LowLatencyInterface,
		public nri::MeshShaderInterface,
		public nri::RayTracingInterface,
		public nri::StreamerInterface,
		public nri::SwapChainInterface,
		public nri::UpscalerInterface {
		inline bool HasCore() const {
			return GetDeviceDesc != nullptr;
		}

		inline bool HasHelper() const {
			return CalculateAllocationNumber != nullptr;
		}

		inline bool HasDescriptorHeap() const {
			return CreateDescriptorHeap != nullptr;
		}

		inline bool HasLowLatency() const {
			return SetLatencySleepMode != nullptr;
		}

		inline bool HasMeshShader() const {
			return CmdDrawMeshTasks != nullptr;
		}

		inline bool HasRayTracing() const {
			return CreateRayTracingPipeline != nullptr;
		}

		inline bool HasStreamer() const {
			return CreateStreamer != nullptr;
		}

		inline bool HasSwapChain() const {
			return CreateSwapChain != nullptr;
		}

		inline bool HasUpscaler() const {
			return CreateUpscaler != nullptr;
		}
	};

	[[nodiscard]] constexpr std::string_view to_string(nri::Result result) noexcept
	{
		switch (result)
		{
			case nri::Result::DEVICE_LOST:      return "DEVICE_LOST";
			case nri::Result::OUT_OF_DATE:      return "OUT_OF_DATE";
			case nri::Result::INVALID_SDK:      return "INVALID_SDK";
			case nri::Result::SUCCESS:          return "SUCCESS";
			case nri::Result::FAILURE:          return "FAILURE";
			case nri::Result::INVALID_ARGUMENT: return "INVALID_ARGUMENT";
			case nri::Result::OUT_OF_MEMORY:    return "OUT_OF_MEMORY";
			case nri::Result::UNSUPPORTED:      return "UNSUPPORTED";
			default:                            break;
		}

		return "UNKNOWN";
	}

	class NriErrorCategory final : public std::error_category
	{
	public:
		constexpr NriErrorCategory() noexcept = default;

		[[nodiscard]] const char* name() const noexcept override
		{
			return "nri";
		}

		[[nodiscard]] std::string message(int value) const override
		{
			return std::string{ to_string(static_cast<nri::Result>(value)) };
		}

		[[nodiscard]] std::error_condition default_error_condition(int value) const noexcept override
		{
			switch (static_cast<nri::Result>(value))
			{
				case nri::Result::INVALID_ARGUMENT: return std::errc::invalid_argument;
				case nri::Result::OUT_OF_MEMORY:    return std::errc::not_enough_memory;
				case nri::Result::UNSUPPORTED:      return std::errc::not_supported;
				case nri::Result::DEVICE_LOST:      return make_error_condition(Condition::DeviceLost);
				case nri::Result::OUT_OF_DATE:      return make_error_condition(Condition::SurfaceOutOfDate);
				default:                            return { value, *this };
			}
		}
	};

	inline constinit const NriErrorCategory g_nri_category{};

	[[nodiscard]] inline std::error_code to_error_code(nri::Result result) noexcept
	{
		return { static_cast<int>(result), g_nri_category };
	}


	[[nodiscard]] inline Status nri_check(
		nri::Result          result,
		ErrorCode            code,
		std::string_view     what,
		std::source_location location = std::source_location::current()
	) noexcept
	{
		if (result == nri::Result::SUCCESS) [[likely]]
		{
			return success();
		}

		return make_error(code, to_error_code(result), what, location);
	}


	template <typename T, auto Destroy>
	class Owned
	{
	public:
		using element_type = T;

		Owned() noexcept = default;

		Owned(const Owned&) = delete;
		Owned& operator=(const Owned&) = delete;

		Owned(Owned&& other) noexcept
			: m_nri{ other.m_nri }
			, m_object{ std::exchange(other.m_object, nullptr) }
		{}

		Owned& operator=(Owned&& other) noexcept
		{
			if (this != &other)
			{
				reset();
				m_nri = other.m_nri;
				m_object = std::exchange(other.m_object, nullptr);
			}

			return *this;
		}

		~Owned() noexcept
		{
			reset();
		}

	public:
		void reset() noexcept
		{
			if (m_object)
			{
				(m_nri->*Destroy)(m_object);
				m_object = nullptr;
			}
		}

		[[nodiscard]] T*& out(const NRIInterface& nri) noexcept
		{
			reset();
			m_nri = &nri;
			return m_object;
		}

		[[nodiscard]] T* get() const noexcept
		{
			return m_object;
		}

		[[nodiscard]] T& operator*() const noexcept
		{
			return *m_object;
		}

		[[nodiscard]] explicit operator bool() const noexcept
		{
			return m_object != nullptr;
		}

	private:
		const NRIInterface* m_nri{};
		T* m_object{};
	};

	using CommandAllocatorHandle = Owned<nri::CommandAllocator, &nri::CoreInterface::DestroyCommandAllocator>;
	using CommandBufferHandle = Owned<nri::CommandBuffer, &nri::CoreInterface::DestroyCommandBuffer>;
	using DescriptorPoolHandle = Owned<nri::DescriptorPool, &nri::CoreInterface::DestroyDescriptorPool>;
	using BufferHandle = Owned<nri::Buffer, &nri::CoreInterface::DestroyBuffer>;
	using TextureHandle = Owned<nri::Texture, &nri::CoreInterface::DestroyTexture>;
	using DescriptorHandle = Owned<nri::Descriptor, &nri::CoreInterface::DestroyDescriptor>;
	using PipelineLayoutHandle = Owned<nri::PipelineLayout, &nri::CoreInterface::DestroyPipelineLayout>;
	using PipelineHandle = Owned<nri::Pipeline, &nri::CoreInterface::DestroyPipeline>;
	using QueryPoolHandle = Owned<nri::QueryPool, &nri::CoreInterface::DestroyQueryPool>;
	using FenceHandle = Owned<nri::Fence, &nri::CoreInterface::DestroyFence>;
	using MemoryHandle = Owned<nri::Memory, &nri::CoreInterface::FreeMemory>;
	using StreamerHandle = Owned<nri::Streamer, &nri::StreamerInterface::DestroyStreamer>;
	using SwapChainHandle = Owned<nri::SwapChain, &nri::SwapChainInterface::DestroySwapChain>;

	struct DeviceDeleter
	{
		void operator()(nri::Device* device) const noexcept
		{
			nri::nriDestroyDevice(device);
		}
	};

	using DeviceHandle = std::unique_ptr<nri::Device, DeviceDeleter>;
}