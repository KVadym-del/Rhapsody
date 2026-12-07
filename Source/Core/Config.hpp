#pragma once

#include "../Core/Expected.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace Rhapsody::Config
{
	enum class GraphicsApi : u8
	{
		D3D11,
		D3D12,
		Vulkan,
	};

	struct DisplaySettings
	{
		u32  width{ 1920 };
		u32  height{ 1080 };
		std::optional<i32> x{};
		std::optional<i32> y{};
		bool maximized{ false };
		bool vsync{ false };
		bool resizable{ true };
		bool always_active{ false };
	};

	struct RendererSettings
	{
#if defined(_WIN32)
		GraphicsApi api{ GraphicsApi::D3D12 };
#else
		GraphicsApi api{ GraphicsApi::Vulkan };
#endif
		u32         adapter_index{};
		u32         frames_in_flight{ 2 };
		bool        msaa{ false };
		u32         msaa_samples{ 4 };
		bool        debug_api{ false };
		bool        debug_nri{ false };
	};

	struct InputSettings
	{
		f32 mouse_sensitivity{ 1.0f };
	};

	struct EngineConfig
	{
		DisplaySettings  display{};
		RendererSettings renderer{};
		InputSettings    input{};
	};

	[[nodiscard]] Result<EngineConfig> load(
		const std::filesystem::path& file,
		std::span<const std::string_view> overrides = {}
	);

	[[nodiscard]] Status save(const EngineConfig& config, const std::filesystem::path& file);

	[[nodiscard]] Status validate(const EngineConfig& config);
}
