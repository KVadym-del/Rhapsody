#pragma once

#include "AssetFormat.hpp"

#include <Expected.hpp>

#include <span>
#include <vector>

namespace Rhapsody::Assets
{
	inline constexpr i32 COMPRESSION_LEVEL_FAST{ 3 };
	inline constexpr i32 COMPRESSION_LEVEL_SHIP{ 19 };

	[[nodiscard]] Result<std::vector<std::byte>> zstd_compress(std::span<const std::byte> input, i32 level);
	[[nodiscard]] Status zstd_decompress(std::span<const std::byte> input, std::span<std::byte> output);

	struct BlobDesc
	{
		AssetType type{ AssetType::Unknown };
		u16       type_version{};
		Hash128   asset_id{};
		Codec     codec{ Codec::Zstd };
		i32       level{ COMPRESSION_LEVEL_FAST };
	};

	[[nodiscard]] Result<std::vector<std::byte>> encode_blob(const BlobDesc& desc, std::span<const std::byte> payload);

	[[nodiscard]] Result<BlobHeader> read_blob_header(std::span<const std::byte> blob);

	struct DecodedBlob
	{
		BlobHeader      header{};
		std::vector<std::byte> payload{};
	};

	[[nodiscard]] Result<DecodedBlob> decode_blob(std::span<const std::byte> blob, AssetType expected_type, u16 expected_type_version);

	[[nodiscard]] Result<std::vector<std::byte>> recompress_blob(std::span<const std::byte> blob, Codec codec, i32 level);
}
