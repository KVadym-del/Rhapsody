#pragma once

#include "Guid.hpp"

#include <AssetTypes.hpp>

#include <Expected.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Rhapsody::World
{
	enum class AssetKind : u8
	{
		Mesh,
		Texture,
	};

	struct MeshImportSettings
	{
		bool generate_lods{ true };
	};

	struct TextureImportSettings
	{
		Assets::TextureUsage usage{ Assets::TextureUsage::ColorSRGB };
		bool                 generate_mips{ true };
	};

	// Contents of "<source>.meta" (JSON), committed next to the source file.
	struct AssetMeta
	{
		u32                                  version{ 1 };
		Guid                                 guid{};
		AssetKind                            kind{ AssetKind::Mesh };
		std::optional<MeshImportSettings>    mesh{};
		std::optional<TextureImportSettings> texture{};
	};

	struct AssetRecord
	{
		Guid        guid{};
		std::string path{};
		AssetMeta   meta{};
	};

	class AssetRegistry
	{
	public:
		[[nodiscard]] static Result<AssetRegistry> open(const std::filesystem::path& asset_root);

		[[nodiscard]] Status rescan();

		[[nodiscard]] Result<Guid> import_mesh(std::string_view path, const MeshImportSettings& settings = {});
		[[nodiscard]] Result<Guid> import_texture(std::string_view path, const TextureImportSettings& settings = {});

		[[nodiscard]] const AssetRecord* find(const Guid& guid) const noexcept;
		[[nodiscard]] const AssetRecord* find_path(std::string_view path) const;

		[[nodiscard]] Result<Assets::MeshRequest>    mesh_request(const Guid& guid) const;
		[[nodiscard]] Result<Assets::TextureRequest> texture_request(const Guid& guid) const;

		[[nodiscard]] const std::filesystem::path& asset_root() const noexcept { return m_root; }
		[[nodiscard]] std::filesystem::path        source_path(std::string_view path) const;
		[[nodiscard]] std::filesystem::path        meta_path(std::string_view path) const;
		[[nodiscard]] usize                        size() const noexcept { return m_records.size(); }

	private:
		explicit AssetRegistry(std::filesystem::path root);

		[[nodiscard]] Result<Guid> import(std::string_view path, AssetMeta meta);
		void                       add(AssetRecord record);

		std::filesystem::path                  m_root{};
		std::unordered_map<Guid, AssetRecord>  m_records{};
		std::unordered_map<std::string, Guid>  m_by_path{};
	};

	[[nodiscard]] Assets::MeshRequest    make_mesh_request(const Guid& guid, std::string_view path, const MeshImportSettings& settings);
	[[nodiscard]] Assets::TextureRequest make_texture_request(const Guid& guid, std::string_view path, const TextureImportSettings& settings);
}
