#include "AssetSystem.hpp"
#include "Blob.hpp"

#include <Log.hpp>

#include <chrono>
#include <fstream>

namespace Rhapsody::Assets
{
	namespace
	{
		using Log::Category;

		[[nodiscard]] std::string_view to_string(BlobSource source) noexcept
		{
			switch (source)
			{
				case BlobSource::Pack:       return "pack";
				case BlobSource::Cache:      return "cache";
				case BlobSource::Cooked:     return "cooked";
				case BlobSource::StaleCache: return "stale cache";
			}
			return "?";
		}

		[[nodiscard]] bool blob_matches(std::span<const std::byte> blob, AssetType type, u16 type_version) noexcept
		{
			const auto header{ read_blob_header(blob) };
			return header && header->type == type && header->type_version == type_version;
		}
	}

	AssetSystem::AssetSystem(AssetSystemDesc desc)
		: m_desc{ std::move(desc) }
		, m_cache{ m_desc.cache_directory }
	{}

	Result<std::unique_ptr<AssetSystem>> AssetSystem::create(AssetSystemDesc desc)
	{
		std::unique_ptr<AssetSystem> system{ new AssetSystem{ std::move(desc) } };

		for (const std::filesystem::path& path : system->m_desc.packs)
		{
			auto pack{ PackReader::open(path) };
			if (!pack)
			{
				if (pack.error().is(std::errc::no_such_file_or_directory))
				{
					RH_LOG_DEBUG(Category::Assets, "pack '{}' not present", path.string());
					continue;
				}

				return std::unexpected(std::move(pack).error());
			}

			RH_LOG_INFO(Category::Assets, "mounted pack '{}' ({} assets)", path.string(), (*pack)->entries().size());
			system->m_packs.push_back(std::move(*pack));
		}

		if (!system->m_desc.request_log.empty())
		{
			if (std::ifstream log{ system->m_desc.request_log }; log)
			{
				for (std::string line{}; std::getline(log, line);)
				{
					if (const auto request{ parse_record_line(line) })
					{
						system->m_logged.insert(request_id(*request));
					}
				}
			}
		}

		RH_LOG_INFO(
			Category::Assets,
			"asset system: cache '{}', cooking {}",
			system->m_desc.cache_directory.string(),
			system->has_cooker() ? "enabled" : "disabled"
		);

		return system;
	}

	template <typename CookFn>
	Result<LoadedBlob> AssetSystem::acquire(AssetType type, u16 type_version, const Hash128& id, std::string_view name, CookFn&& cook)
	{
		for (const auto& pack : m_packs)
		{
			if (!pack->contains(id))
			{
				continue;
			}

			auto blob{ pack->read(id) };
			if (blob && blob_matches(*blob, type, type_version))
			{
				return LoadedBlob{ .blob = std::move(*blob), .source = BlobSource::Pack };
			}

			RH_LOG_WARN(Category::Assets, "'{}' in pack '{}' is unreadable or outdated, ignoring it", name, pack->path().string());
		}

		if (!m_desc.cooker)
		{
			if (auto cached{ m_cache.find_any(id) }; cached && blob_matches(*cached, type, type_version))
			{
				return LoadedBlob{ .blob = std::move(*cached), .source = BlobSource::Cache };
			}

			return make_error_fmt(ErrorCode::ASSET_NOT_FOUND, "'{}' ({}) is not in any pack or the cache, and cooking is disabled", name, id.to_hex());
		}

		const Hash128 cook_key{ m_desc.cooker->cook_key(type) };

		if (auto cached{ m_cache.find(id, cook_key) }; cached && blob_matches(*cached, type, type_version))
		{
			return LoadedBlob{ .blob = std::move(*cached), .source = BlobSource::Cache };
		}

		const auto start{ std::chrono::steady_clock::now() };
		auto       cooked{ cook() };

		if (!cooked)
		{
			if (auto stale{ m_cache.find_any(id) }; stale && blob_matches(*stale, type, type_version))
			{
				RH_LOG_ERROR(Category::Assets, "cooking '{}' failed, using the previous version: {}", name, cooked.error());
				return LoadedBlob{ .blob = std::move(*stale), .source = BlobSource::StaleCache };
			}

			return std::unexpected(std::move(cooked).error());
		}

		auto blob{ encode_blob({ .type = type, .type_version = type_version, .asset_id = id, .codec = Codec::Zstd, .level = m_desc.compression_level }, cooked->payload) };
		if (!blob)
		{
			return std::unexpected(std::move(blob).error());
		}

		const auto elapsed{ std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count() };
		RH_LOG_INFO(
			Category::Assets,
			"cooked '{}' in {:.1f} ms: {} -> {} bytes, {} dependencies",
			name,
			elapsed,
			cooked->payload.size(),
			blob->size(),
			cooked->dependencies.size()
		);

		if (auto stored{ m_cache.store(id, cook_key, *blob, cooked->dependencies) }; !stored)
		{
			RH_LOG_WARN(Category::Assets, "could not cache '{}': {}", name, stored.error());
		}

		return LoadedBlob{ .blob = std::move(*blob), .source = BlobSource::Cooked };
	}

	void AssetSystem::record(const AnyRequest& request)
	{
		if (m_desc.request_log.empty())
		{
			return;
		}

		std::scoped_lock lock{ m_log_mutex };
		if (!m_logged.insert(request_id(request)).second)
		{
			return;
		}

		std::error_code error{};
		if (m_desc.request_log.has_parent_path())
		{
			std::filesystem::create_directories(m_desc.request_log.parent_path(), error);
		}

		if (std::ofstream log{ m_desc.request_log, std::ios::app }; log)
		{
			log << to_record_line(request) << '\n';
		}
	}

	Result<LoadedBlob> AssetSystem::load_shader_blob(const ShaderRequest& request)
	{
		const std::string name{ fmt::format("{} [{} {} {}]", request.path, request.entry_point, to_string(request.resolved_stage()), to_string(request.target)) };
		auto blob{ acquire(AssetType::Shader, SHADER_FORMAT_VERSION, request.id(), name, [&] { return m_desc.cooker->cook_shader(request); }) };

		if (blob)
		{
			record(request);
		}
		return blob;
	}

	Result<LoadedBlob> AssetSystem::load_texture_blob(const TextureRequest& request)
	{
		const std::string name{ fmt::format("{} [{}]", request.path, to_string(request.usage)) };
		auto blob{ acquire(AssetType::Texture, TEXTURE_FORMAT_VERSION, request.id(), name, [&] { return m_desc.cooker->cook_texture(request); }) };

		if (blob)
		{
			record(request);
		}
		return blob;
	}

	Result<LoadedBlob> AssetSystem::load_mesh_blob(const MeshRequest& request)
	{
		auto blob{ acquire(AssetType::Mesh, MESH_FORMAT_VERSION, request.id(), request.path, [&] { return m_desc.cooker->cook_mesh(request); }) };

		if (blob)
		{
			record(request);
		}
		return blob;
	}

	Result<LoadedBlob> AssetSystem::load_level_blob(const LevelRequest& request)
	{
		auto blob{ acquire(AssetType::Level, LEVEL_FORMAT_VERSION, request.id(), request.path, [&] { return m_desc.cooker->cook_level(request); }) };

		if (blob)
		{
			record(request);
		}
		return blob;
	}

	Result<std::vector<std::byte>> AssetSystem::load_level(const LevelRequest& request)
	{
		RH_TRY_QUIET(const LoadedBlob loaded, load_level_blob(request));
		RH_TRY_QUIET(DecodedBlob decoded, decode_blob(loaded.blob, AssetType::Level, LEVEL_FORMAT_VERSION));

		RH_LOG_DEBUG(Category::Assets, "level '{}' from {}", request.path, to_string(loaded.source));
		return std::move(decoded.payload);
	}

	Result<ShaderBinary> AssetSystem::load_shader(const ShaderRequest& request)
	{
		RH_TRY_QUIET(const LoadedBlob loaded, load_shader_blob(request));
		RH_TRY_QUIET(const DecodedBlob decoded, decode_blob(loaded.blob, AssetType::Shader, SHADER_FORMAT_VERSION));

		RH_LOG_DEBUG(Category::Assets, "shader '{}' ({}) from {}", request.path, to_string(request.target), to_string(loaded.source));
		return read_shader_payload(decoded.payload);
	}

	Result<TextureData> AssetSystem::load_texture(const TextureRequest& request)
	{
		RH_TRY_QUIET(const LoadedBlob loaded, load_texture_blob(request));
		RH_TRY_QUIET(DecodedBlob decoded, decode_blob(loaded.blob, AssetType::Texture, TEXTURE_FORMAT_VERSION));

		RH_LOG_DEBUG(Category::Assets, "texture '{}' from {}", request.path, to_string(loaded.source));
		return read_texture_payload(std::move(decoded.payload));
	}

	Result<MeshData> AssetSystem::load_mesh(const MeshRequest& request)
	{
		RH_TRY_QUIET(const LoadedBlob loaded, load_mesh_blob(request));
		RH_TRY_QUIET(const DecodedBlob decoded, decode_blob(loaded.blob, AssetType::Mesh, MESH_FORMAT_VERSION));

		RH_LOG_DEBUG(Category::Assets, "mesh '{}' from {}", request.path, to_string(loaded.source));
		return read_mesh_payload(decoded.payload);
	}
}
