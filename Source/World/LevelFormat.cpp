#include "LevelFormat.hpp"
#include "Serialization.hpp"

#include <FileIO.hpp>
#include <FastIO.hpp>
#include <Log.hpp>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace Rhapsody::World
{
	namespace
	{
		using Log::Category;

		constexpr usize MAX_REPORTED_PROBLEMS{ 8 };

		[[nodiscard]] Status check_version(const LevelDocument& level, std::string_view source)
		{
			if (level.version > LEVEL_DOCUMENT_VERSION)
			{
				return make_error_fmt(ErrorCode::LEVEL_LOAD_FAILED, "{} is level format v{}, this build understands up to v{}", source, level.version, LEVEL_DOCUMENT_VERSION);
			}
			return success();
		}
	}

	Result<LevelDocument> read_level_json(const std::filesystem::path& file)
	{
		auto bytes{ FastIO::read(file) };
		if (!bytes)
		{
			return make_error_fmt(ErrorCode::LEVEL_LOAD_FAILED, bytes.error().cause(), "cannot read level '{}'", file.string());
		}

		RH_TRY_QUIET(LevelDocument level, Detail::parse_json<LevelDocument>(
			bytes->text(), file.string(), ErrorCode::LEVEL_LOAD_FAILED));

		RH_CHECK_QUIET(check_version(level, file.string()));
		return level;
	}

	Status write_level_json(const std::filesystem::path& file, const LevelDocument& level)
	{
		RH_TRY_QUIET(const std::string text, Detail::to_json(level, ErrorCode::LEVEL_SAVE_FAILED));
		return FastIO::write_atomic(file, text);
	}

	Result<std::vector<std::byte>> encode_level_beve(const LevelDocument& level)
	{
		std::string buffer{};
		if (const auto error{ glz::write_beve(level, buffer) })
		{
			return make_error_fmt(ErrorCode::LEVEL_SAVE_FAILED, "cannot encode level as BEVE: {}", glz::format_error(error));
		}

		const std::span<const std::byte> bytes{ std::as_bytes(std::span{ buffer }) };
		return std::vector<std::byte>{ bytes.begin(), bytes.end() };
	}

	Result<LevelDocument> decode_level_beve(std::span<const std::byte> bytes)
	{
		const std::string_view view{ reinterpret_cast<const char*>(bytes.data()), bytes.size() };

		LevelDocument level{};
		if (const auto error{ glz::read<Detail::BEVE_READ>(level, view) })
		{
			return make_error_fmt(ErrorCode::LEVEL_LOAD_FAILED, "cannot decode BEVE level: {}", glz::format_error(error));
		}

		RH_CHECK_QUIET(check_version(level, "cooked level"));
		return level;
	}

	Status validate_level(const LevelDocument& level, const AssetRegistry* registry)
	{
		std::vector<std::string> problems{};
		const auto report{ [&](std::string text) { problems.push_back(std::move(text)); } };

		const auto label{ [](const EntityData& entity) { return fmt::format("'{}' ({})", entity.name, entity.id.to_string()); } };

		std::unordered_map<Guid, usize> index{};
		for (usize i{}; i < level.entities.size(); ++i)
		{
			const EntityData& entity{ level.entities[i] };
			if (!entity.id.is_valid())
			{
				report(fmt::format("entity #{} '{}' has no valid id", i, entity.name));
			}
			else if (!index.emplace(entity.id, i).second)
			{
				report(fmt::format("entity {} reuses an id", label(entity)));
			}
		}

		std::unordered_set<Guid> table{};
		for (const LevelAssetEntry& asset : level.assets)
		{
			table.insert(asset.guid);
		}

		for (usize i{}; i < level.entities.size(); ++i)
		{
			const EntityData& entity{ level.entities[i] };

			if (entity.parent)
			{
				const auto parent{ index.find(*entity.parent) };
				if (parent == index.end())
				{
					report(fmt::format("entity {} has a missing parent {}", label(entity), entity.parent->to_string()));
				}
				else if (parent->second >= i)
				{
					report(fmt::format("entity {} is listed before its parent", label(entity)));
				}
			}

			const DirectX::XMVECTOR q{ DirectX::XMLoadFloat4(&entity.transform.rotation) };
			if (std::abs(DirectX::XMVectorGetX(DirectX::XMVector4Length(q)) - 1.0f) > 1e-3f)
			{
				report(fmt::format("entity {} has a non-unit rotation quaternion", label(entity)));
			}

			if (entity.mesh)
			{
				const bool known{ registry
					? (registry->find(*entity.mesh) && registry->find(*entity.mesh)->meta.kind == AssetKind::Mesh)
					: table.contains(*entity.mesh) };

				if (!known)
				{
					report(fmt::format("entity {} references unknown mesh {}", label(entity), entity.mesh->to_string()));
				}
			}
		}

		if (problems.empty())
		{
			return success();
		}

		std::string message{ fmt::format("level '{}': {} problem(s)", level.name, problems.size()) };
		for (usize i{}; i < std::min(problems.size(), MAX_REPORTED_PROBLEMS); ++i)
		{
			message += "; " + problems[i];
		}

		for (const std::string& problem : problems)
		{
			RH_LOG_ERROR(Category::Assets, "level '{}': {}", level.name, problem);
		}

		return make_error(ErrorCode::LEVEL_INVALID, message);
	}

	Result<Assets::CookResult> cook_level(const Assets::LevelRequest& request, const std::filesystem::path& asset_root)
	{
		RH_TRY_QUIET(const AssetRegistry registry, AssetRegistry::open(asset_root));

		const std::filesystem::path source{ registry.source_path(request.path) };
		RH_TRY_QUIET(LevelDocument level, read_level_json(source));
		RH_CHECK_QUIET(validate_level(level, &registry));

		Assets::CookResult result{};
		result.dependencies.push_back(source);

		std::vector<Guid> referenced{};
		for (const EntityData& entity : level.entities)
		{
			if (entity.mesh)
			{
				referenced.push_back(*entity.mesh);
			}
		}

		std::ranges::sort(referenced);
		const auto [first, last]{ std::ranges::unique(referenced) };
		referenced.erase(first, last);

		level.assets.clear();
		for (const Guid& guid : referenced)
		{
			const AssetRecord& record{ *registry.find(guid) };
			level.assets.push_back({ .guid = guid, .kind = record.meta.kind, .path = record.path, .mesh = record.meta.mesh, .texture = record.meta.texture });
			result.dependencies.push_back(registry.meta_path(record.path));
		}

		RH_TRY_QUIET(std::vector<std::byte> payload, encode_level_beve(level));
		result.payload = std::move(payload);
		return result;
	}
}
