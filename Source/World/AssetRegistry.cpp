#include "AssetRegistry.hpp"
#include "Serialization.hpp"

#include <FileIO.hpp>
#include <FastIO.hpp>
#include <Log.hpp>

#include <algorithm>
#include <cctype>

namespace Rhapsody::World
{
	namespace
	{
		using Log::Category;

		constexpr std::string_view META_EXTENSION{ ".meta" };

		[[nodiscard]] std::string lower_extension(std::string_view path)
		{
			std::string extension{ std::filesystem::path{ path }.extension().string() };
			std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return extension;
		}

		[[nodiscard]] std::filesystem::path to_fs(std::string_view utf8)
		{
			return std::filesystem::path{ std::u8string{ utf8.begin(), utf8.end() } };
		}
	}

	Assets::MeshRequest make_mesh_request(const Guid& guid, std::string_view path, const MeshImportSettings& settings)
	{
		return { .path = std::string{ path }, .generate_lods = settings.generate_lods, .guid = guid.value };
	}

	Assets::TextureRequest make_texture_request(const Guid& guid, std::string_view path, const TextureImportSettings& settings)
	{
		return { .path = std::string{ path }, .usage = settings.usage, .generate_mips = settings.generate_mips, .guid = guid.value };
	}

	AssetRegistry::AssetRegistry(std::filesystem::path root)
		: m_root{ std::move(root) }
	{}

	Result<AssetRegistry> AssetRegistry::open(const std::filesystem::path& asset_root)
	{
		std::error_code error{};
		if (!std::filesystem::is_directory(asset_root, error))
		{
			return make_error_fmt(ErrorCode::ASSET_REGISTRY_FAILED, "asset root '{}' is not a directory", asset_root.string());
		}

		AssetRegistry registry{ std::filesystem::absolute(asset_root, error).lexically_normal() };
		RH_CHECK_QUIET(registry.rescan());
		return registry;
	}

	std::filesystem::path AssetRegistry::source_path(std::string_view path) const
	{
		return m_root / to_fs(Assets::normalize_asset_path(path).string());
	}

	std::filesystem::path AssetRegistry::meta_path(std::string_view path) const
	{
		std::filesystem::path meta{ source_path(path) };
		meta += META_EXTENSION;
		return meta;
	}

	void AssetRegistry::add(AssetRecord record)
	{
		m_by_path[record.path] = record.guid;
		m_records[record.guid] = std::move(record);
	}

	Status AssetRegistry::rescan()
	{
		m_records.clear();
		m_by_path.clear();

		std::error_code error{};
		u32 skipped{};

		for (auto it{ std::filesystem::recursive_directory_iterator{ m_root, std::filesystem::directory_options::skip_permission_denied, error } };
			!error && it != std::filesystem::recursive_directory_iterator{}; it.increment(error))
		{
			const std::filesystem::path& meta_file{ it->path() };
			if (!it->is_regular_file() || meta_file.extension() != META_EXTENSION)
			{
				continue;
			}

			std::filesystem::path source{ meta_file };
			source.replace_extension(); // "crate.gltf.meta" -> "crate.gltf"

			const std::string relative{ Assets::normalize_asset_path(std::filesystem::relative(source, m_root).generic_string()).string() };

			auto bytes{ FastIO::read(meta_file) };
			if (!bytes)
			{
				RH_LOG_WARN(Category::Assets, "registry: cannot read '{}': {:s}", meta_file.string(), bytes.error());
				++skipped;
				continue;
			}

			auto meta{ Detail::parse_json<AssetMeta>(bytes->text(), meta_file.string(), ErrorCode::ASSET_REGISTRY_FAILED) };
			if (!meta || !meta->guid.is_valid())
			{
				RH_LOG_WARN(Category::Assets, "registry: '{}' is not a valid .meta file, ignoring it", meta_file.string());
				++skipped;
				continue;
			}

			if (!std::filesystem::is_regular_file(source, error))
			{
				RH_LOG_WARN(Category::Assets, "registry: '{}' has no source file (moved without its .meta?)", meta_file.string());
				++skipped;
				continue;
			}

			if (const AssetRecord* existing{ find(meta->guid) })
			{
				RH_LOG_ERROR(
					Category::Assets,
					"registry: '{}' and '{}' share GUID {}; delete the duplicate .meta so the copy gets a new GUID",
					existing->path, relative, meta->guid.to_string()
				);
				++skipped;
				continue;
			}

			add({ .guid = meta->guid, .path = relative, .meta = std::move(*meta) });
		}

		if (error)
		{
			return make_error_fmt(ErrorCode::ASSET_REGISTRY_FAILED, error, "cannot scan '{}'", m_root.string());
		}

		RH_LOG_INFO(Category::Assets, "asset registry: {} assets under '{}'{}", m_records.size(), m_root.string(),
			skipped ? fmt::format(", {} .meta file(s) skipped", skipped) : std::string{});
		return success();
	}

	Result<Guid> AssetRegistry::import(std::string_view path, AssetMeta meta)
	{
		const std::string normalized{ Assets::normalize_asset_path(path).string() };

		if (const AssetRecord* existing{ find_path(normalized) })
		{
			if (existing->meta.kind != meta.kind)
			{
				return make_error_fmt(ErrorCode::ASSET_REGISTRY_FAILED, "'{}' is already registered as a different asset kind", normalized);
			}
			return existing->guid;
		}

		std::error_code error{};
		if (!std::filesystem::is_regular_file(source_path(normalized), error))
		{
			return make_error_fmt(ErrorCode::FILE_NOT_FOUND, "cannot import '{}': no such file under '{}'", normalized, m_root.string());
		}

		meta.guid = Guid::generate();

		RH_TRY_QUIET(const std::string text, Detail::to_json(meta, ErrorCode::ASSET_REGISTRY_FAILED));
		RH_CHECK_QUIET(FastIO::write_atomic(meta_path(normalized), text));

		RH_LOG_INFO(Category::Assets, "registry: imported '{}' as {}", normalized, meta.guid.to_string());

		const Guid guid{ meta.guid };
		add({ .guid = guid, .path = normalized, .meta = std::move(meta) });
		return guid;
	}

	Result<Guid> AssetRegistry::import_mesh(std::string_view path, const MeshImportSettings& settings)
	{
		const std::string extension{ lower_extension(path) };
		if (extension != ".gltf" && extension != ".glb" && extension != ".fbx" && extension != ".obj")
		{
			return make_error_fmt(ErrorCode::ASSET_REGISTRY_FAILED, "'{}' is not a mesh (.gltf .glb .fbx .obj)", path);
		}

		return import(path, { .kind = AssetKind::Mesh, .mesh = settings });
	}

	Result<Guid> AssetRegistry::import_texture(std::string_view path, const TextureImportSettings& settings)
	{
		return import(path, { .kind = AssetKind::Texture, .texture = settings });
	}

	const AssetRecord* AssetRegistry::find(const Guid& guid) const noexcept
	{
		const auto it{ m_records.find(guid) };
		return it != m_records.end() ? &it->second : nullptr;
	}

	const AssetRecord* AssetRegistry::find_path(std::string_view path) const
	{
		const auto it{ m_by_path.find(Assets::normalize_asset_path(path).string()) };
		return it != m_by_path.end() ? find(it->second) : nullptr;
	}

	Result<Assets::MeshRequest> AssetRegistry::mesh_request(const Guid& guid) const
	{
		const AssetRecord* record{ find(guid) };
		if (!record || record->meta.kind != AssetKind::Mesh)
		{
			return make_error_fmt(ErrorCode::ASSET_NOT_FOUND, "no mesh with GUID {} in the registry", guid.to_string());
		}

		return make_mesh_request(guid, record->path, record->meta.mesh.value_or(MeshImportSettings{}));
	}

	Result<Assets::TextureRequest> AssetRegistry::texture_request(const Guid& guid) const
	{
		const AssetRecord* record{ find(guid) };
		if (!record || record->meta.kind != AssetKind::Texture)
		{
			return make_error_fmt(ErrorCode::ASSET_NOT_FOUND, "no texture with GUID {} in the registry", guid.to_string());
		}

		return make_texture_request(guid, record->path, record->meta.texture.value_or(TextureImportSettings{}));
	}
}
