#pragma once

#include "AssetTypes.hpp"
#include "Blob.hpp"
#include "DerivedDataCache.hpp"
#include "PackFile.hpp"

#include <Expected.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace Rhapsody::Assets
{
	struct CookResult
	{
		std::vector<std::byte>             payload{};
		std::vector<std::filesystem::path> dependencies{};
	};

	class IAssetCooker
	{
	public:
		virtual ~IAssetCooker() = default;

		[[nodiscard]] virtual Hash128 cook_key(AssetType type) const = 0;

		[[nodiscard]] virtual Result<CookResult> cook_shader(const ShaderRequest& request) = 0;
		[[nodiscard]] virtual Result<CookResult> cook_texture(const TextureRequest& request) = 0;
		[[nodiscard]] virtual Result<CookResult> cook_mesh(const MeshRequest& request) = 0;
		[[nodiscard]] virtual Result<CookResult> cook_level(const LevelRequest& request) = 0;
	};

	struct AssetSystemDesc
	{
		std::filesystem::path              cache_directory{ "Cache" };
		std::vector<std::filesystem::path> packs{};
		std::shared_ptr<IAssetCooker>      cooker{};
		i32                                compression_level{ COMPRESSION_LEVEL_FAST };
		std::filesystem::path              request_log{};
	};

	enum class BlobSource : u8
	{
		Pack,
		Cache,
		Cooked,
		StaleCache,
	};

	struct LoadedBlob
	{
		std::vector<std::byte> blob{};
		BlobSource      source{};
	};

	class AssetSystem
	{
	public:
		[[nodiscard]] static Result<std::unique_ptr<AssetSystem>> create(AssetSystemDesc desc);

		[[nodiscard]] Result<ShaderBinary> load_shader(const ShaderRequest& request);
		[[nodiscard]] Result<TextureData>  load_texture(const TextureRequest& request);
		[[nodiscard]] Result<MeshData>     load_mesh(const MeshRequest& request);
		[[nodiscard]] Result<std::vector<std::byte>> load_level(const LevelRequest& request);

		[[nodiscard]] Result<LoadedBlob> load_shader_blob(const ShaderRequest& request);
		[[nodiscard]] Result<LoadedBlob> load_texture_blob(const TextureRequest& request);
		[[nodiscard]] Result<LoadedBlob> load_mesh_blob(const MeshRequest& request);
		[[nodiscard]] Result<LoadedBlob> load_level_blob(const LevelRequest& request);

		[[nodiscard]] bool has_cooker() const noexcept { return m_desc.cooker != nullptr; }
		[[nodiscard]] const DerivedDataCache& cache() const noexcept { return m_cache; }

	private:
		explicit AssetSystem(AssetSystemDesc desc);

		template <typename CookFn>
		[[nodiscard]] Result<LoadedBlob> acquire(AssetType type, u16 type_version, const Hash128& id, std::string_view name, CookFn&& cook);

		void record(const AnyRequest& request);

	private:
		AssetSystemDesc                          m_desc{};
		DerivedDataCache                         m_cache;
		std::vector<std::unique_ptr<PackReader>> m_packs{};

		std::mutex                               m_log_mutex{};
		std::unordered_set<Hash128>              m_logged{};
	};
}
