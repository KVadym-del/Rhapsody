#include "DerivedDataCache.hpp"
#include "AssetFormat.hpp"
#include "Blob.hpp"
#include "FileIO.hpp"
#include "FastIO.hpp"

#include <Log.hpp>

#include <chrono>
#include <string>
#include <fmt/std.h>

namespace Rhapsody::Assets
{
	namespace
	{
		using Log::Category;

		constexpr u32 MANIFEST_MAGIC{ make_fourcc('R', 'H', 'D', 'C') };
		constexpr u32 MANIFEST_VERSION{ 1 };

		struct ManifestHeader
		{
			u32     magic{ MANIFEST_MAGIC };
			u32     version{ MANIFEST_VERSION };
			Hash128 cook_key{};
			Hash128 blob_hash{};
			u32     dependency_count{};
			u32     reserved{};
		};

		struct ManifestDependency
		{
			Hash128 content{};
			u64     size{};
			i64     mtime{};
			u32     path_size{};
			u32     reserved{};
		};

		struct FileStamp
		{
			u64 size{};
			i64 mtime{};
		};

		[[nodiscard]] std::optional<FileStamp> stamp(const std::filesystem::path& path) noexcept
		{
			std::error_code error{};
			const auto size{ std::filesystem::file_size(path, error) };
			if (error)
			{
				return std::nullopt;
			}

			const auto time{ std::filesystem::last_write_time(path, error) };
			if (error)
			{
				return std::nullopt;
			}

			return FileStamp{ .size = size, .mtime = static_cast<i64>(time.time_since_epoch().count()) };
		}

		struct Manifest
		{
			ManifestHeader header{};
			struct Dependency
			{
				ManifestDependency    info{};
				std::filesystem::path path{};
			};
			std::vector<Dependency> dependencies{};
		};

		[[nodiscard]] std::optional<Manifest> parse_manifest(std::span<const std::byte> bytes)
		{
			Manifest manifest{};
			if (!read_at(bytes, 0, manifest.header) || manifest.header.magic != MANIFEST_MAGIC || manifest.header.version != MANIFEST_VERSION)
			{
				return std::nullopt;
			}

			u64 offset{ sizeof(ManifestHeader) };
			manifest.dependencies.reserve(manifest.header.dependency_count);

			for (u32 i{}; i < manifest.header.dependency_count; ++i)
			{
				Manifest::Dependency dependency{};
				if (!read_at(bytes, offset, dependency.info))
				{
					return std::nullopt;
				}
				offset += sizeof(ManifestDependency);

				if (!range_in_bounds(bytes, offset, dependency.info.path_size))
				{
					return std::nullopt;
				}

				const std::u8string text(reinterpret_cast<const char8_t*>(bytes.data() + offset), dependency.info.path_size);
				dependency.path = std::filesystem::path{ text };
				offset += dependency.info.path_size;

				manifest.dependencies.push_back(std::move(dependency));
			}

			return manifest;
		}
	}

	DerivedDataCache::DerivedDataCache(std::filesystem::path directory)
		: m_directory{ std::move(directory) }
	{}

	std::filesystem::path DerivedDataCache::entry_path(const Hash128& asset_id, std::string_view extension) const
	{
		const std::string hex{ asset_id.to_hex() };
		return m_directory / hex.substr(0, 2) / (hex + std::string{ extension });
	}

	std::optional<std::vector<std::byte>> DerivedDataCache::find_any(const Hash128& asset_id) const
	{
		const auto blob{ FastIO::read(entry_path(asset_id, ".rha")) };
		if (!blob)
		{
			return std::nullopt;
		}

		const std::span<const std::byte> bytes{ blob->bytes() };
		return std::vector<std::byte>{ bytes.begin(), bytes.end() };
	}

	std::optional<std::vector<std::byte>> DerivedDataCache::find(const Hash128& asset_id, const Hash128& cook_key) const
	{
		const auto manifest_bytes{ FastIO::read(entry_path(asset_id, ".dep")) };
		if (!manifest_bytes)
		{
			return std::nullopt;
		}

		const auto manifest{ parse_manifest(manifest_bytes->bytes()) };
		if (!manifest || manifest->header.cook_key != cook_key)
		{
			return std::nullopt;
		}

		for (const Manifest::Dependency& dependency : manifest->dependencies)
		{
			const auto current{ stamp(dependency.path) };
			if (!current)
			{
				RH_LOG_DEBUG(Category::Assets, "cache miss {}: dependency '{}' is gone", asset_id.to_hex(), dependency.path.string());
				return std::nullopt;
			}

			if (current->size == dependency.info.size && current->mtime == dependency.info.mtime)
			{
				continue; // fast path: untouched file
			}

			const auto content{ hash_file(dependency.path) };
			if (!content || *content != dependency.info.content)
			{
				RH_LOG_DEBUG(Category::Assets, "cache miss {}: '{}' changed", asset_id.to_hex(), dependency.path.string());
				return std::nullopt;
			}
		}

		auto blob{ find_any(asset_id) };
		if (!blob || hash_bytes(*blob) != manifest->header.blob_hash)
		{
			return std::nullopt;
		}

		return blob;
	}

	Status DerivedDataCache::store(
		const Hash128&                         asset_id,
		const Hash128&                         cook_key,
		std::span<const std::byte>                    blob,
		std::span<const std::filesystem::path> dependencies
	)
	{
		ByteWriter writer{};

		const ManifestHeader header{
			.cook_key = cook_key,
			.blob_hash = hash_bytes(blob),
			.dependency_count = static_cast<u32>(dependencies.size()),
		};
		writer.write(header);

		for (const std::filesystem::path& dependency : dependencies)
		{
			const auto current{ stamp(dependency) };
			auto       content{ hash_file(dependency) };

			if (!current || !content)
			{
				return make_error_fmt(ErrorCode::ASSET_CACHE_WRITE_FAILED, "cannot stamp dependency '{}'", dependency.string());
			}

			const std::u8string text{ dependency.generic_u8string() };

			writer.write(ManifestDependency{
				.content = *content,
				.size = current->size,
				.mtime = current->mtime,
				.path_size = static_cast<u32>(text.size()),
			});
			writer.write(text.data(), text.size());
		}

		// Blob first, manifest last: a manifest only ever points at a complete blob.
		if (auto status{ FastIO::write_atomic(entry_path(asset_id, ".rha"), blob) }; !status)
		{
			return status;
		}

		return FastIO::write_atomic(entry_path(asset_id, ".dep"), writer.bytes());
	}
}
