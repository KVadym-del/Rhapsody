#pragma once

#include "Importers.hpp"

#include <Expected.hpp>

#include <vector>

namespace Rhapsody::AssetCooker
{
	struct MeshCookSettings
	{
		bool generate_lods{ true };
		bool meshopt_encode{ true };
		f32  lod_target_error{ 0.02f };
	};

	[[nodiscard]] Result<std::vector<std::byte>> cook_mesh_payload(ImportedScene scene, const MeshCookSettings& settings);
}
