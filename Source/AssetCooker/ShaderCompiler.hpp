#pragma once

#include <AssetTypes.hpp>

#include <Expected.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace Rhapsody::AssetCooker
{
	struct ShaderCompileOutput
	{
		std::vector<std::byte>             bytecode{};
		std::vector<std::filesystem::path> dependencies{};
		std::string                        warnings{};
	};

	class ShaderCompiler
	{
	public:
		~ShaderCompiler() noexcept;

		ShaderCompiler(const ShaderCompiler&) = delete;
		ShaderCompiler& operator=(const ShaderCompiler&) = delete;

		[[nodiscard]] static Result<std::unique_ptr<ShaderCompiler>> create();

		[[nodiscard]] const Assets::Hash128& version_hash() const noexcept { return m_version_hash; }
		[[nodiscard]] const std::string&     version_string() const noexcept { return m_version_string; }

		[[nodiscard]] Result<ShaderCompileOutput> compile(
			const Assets::ShaderRequest&           request,
			const std::filesystem::path&           source,
			std::span<const std::filesystem::path> include_directories
		);

	private:
		ShaderCompiler();

		struct Impl;
		std::unique_ptr<Impl> m_impl;
		Assets::Hash128       m_version_hash{};
		std::string           m_version_string{};
	};
}
