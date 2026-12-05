#include "Blob.hpp"
#include "FileIO.hpp"

#include <zstd.h>

#include <cstring>

namespace Rhapsody::Assets
{
	Result<std::vector<std::byte>> zstd_compress(std::span<const std::byte> input, i32 level)
	{
		std::vector<std::byte> output(ZSTD_compressBound(input.size()));

		const usize written{ ZSTD_compress(output.data(), output.size(), input.data(), input.size(), level) };
		if (ZSTD_isError(written))
		{
			return make_error_fmt(ErrorCode::ASSET_COMPRESSION_FAILED, "zstd: {}", ZSTD_getErrorName(written));
		}

		output.resize(written);
		return output;
	}

	Status zstd_decompress(std::span<const std::byte> input, std::span<std::byte> output)
	{
		const usize written{ ZSTD_decompress(output.data(), output.size(), input.data(), input.size()) };
		if (ZSTD_isError(written))
		{
			return make_error_fmt(ErrorCode::ASSET_DECOMPRESSION_FAILED, "zstd: {}", ZSTD_getErrorName(written));
		}

		if (written != output.size())
		{
			return make_error_fmt(ErrorCode::ASSET_DECOMPRESSION_FAILED, "zstd: expected {} bytes, got {}", output.size(), written);
		}

		return success();
	}

	Result<std::vector<std::byte>> encode_blob(const BlobDesc& desc, std::span<const std::byte> payload)
	{
		std::vector<std::byte> compressed{};
		Codec           codec{ desc.codec };

		if (codec == Codec::Zstd)
		{
			auto result{ zstd_compress(payload, desc.level) };
			if (!result)
			{
				return std::unexpected(std::move(result).error());
			}

			compressed = std::move(*result);

			// Not worth paying for decompression if it saves less than ~3%.
			if (compressed.size() + compressed.size() / 32 >= payload.size())
			{
				codec = Codec::None;
			}
		}

		const std::span<const std::byte> stored{ codec == Codec::None ? payload : std::span<const std::byte>{ compressed } };

		const BlobHeader header{
			.type = desc.type,
			.type_version = desc.type_version,
			.codec = codec,
			.asset_id = desc.asset_id,
			.payload_hash = hash_bytes(stored),
			.stored_size = stored.size(),
			.payload_size = payload.size(),
		};

		std::vector<std::byte> blob(sizeof(BlobHeader) + stored.size());
		std::memcpy(blob.data(), &header, sizeof(header));
		if (!stored.empty())
		{
			std::memcpy(blob.data() + sizeof(header), stored.data(), stored.size());
		}

		return blob;
	}

	Result<BlobHeader> read_blob_header(std::span<const std::byte> blob)
	{
		BlobHeader header{};
		if (!read_at(blob, 0, header))
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "blob smaller than its header");
		}

		if (header.magic != BLOB_MAGIC)
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "not an asset blob (bad magic)");
		}

		if (header.format_version != BLOB_FORMAT_VERSION)
		{
			return make_error_fmt(ErrorCode::ASSET_VERSION_MISMATCH, "blob format v{}, expected v{}", header.format_version, BLOB_FORMAT_VERSION);
		}

		if (header.stored_size != blob.size() - sizeof(BlobHeader))
		{
			return make_error_fmt(ErrorCode::CORRUPTED_FILE, "blob stored size {} does not match {} available bytes", header.stored_size, blob.size() - sizeof(BlobHeader));
		}

		return header;
	}

	Result<DecodedBlob> decode_blob(std::span<const std::byte> blob, AssetType expected_type, u16 expected_type_version)
	{
		auto header{ read_blob_header(blob) };
		if (!header)
		{
			return std::unexpected(std::move(header).error());
		}

		if (header->type != expected_type)
		{
			return make_error_fmt(ErrorCode::CORRUPTED_FILE, "blob holds asset type {}, expected {}", static_cast<u32>(header->type), static_cast<u32>(expected_type));
		}

		if (header->type_version != expected_type_version)
		{
			return make_error_fmt(ErrorCode::ASSET_VERSION_MISMATCH, "asset payload v{}, expected v{}", header->type_version, expected_type_version);
		}

		const std::span<const std::byte> stored{ blob.subspan(sizeof(BlobHeader)) };
		if (hash_bytes(stored) != header->payload_hash)
		{
			return make_error(ErrorCode::CORRUPTED_FILE, "blob payload hash mismatch");
		}

		DecodedBlob decoded{ .header = *header };

		switch (header->codec)
		{
			case Codec::None:
			{
				if (header->payload_size != stored.size())
				{
					return make_error(ErrorCode::CORRUPTED_FILE, "uncompressed blob size mismatch");
				}

				decoded.payload.assign(stored.begin(), stored.end());
				break;
			}
			case Codec::Zstd:
			{
				decoded.payload.resize(static_cast<usize>(header->payload_size));
				if (auto status{ zstd_decompress(stored, decoded.payload) }; !status)
				{
					return std::unexpected(std::move(status).error());
				}
				break;
			}
			default:
				return make_error_fmt(ErrorCode::CORRUPTED_FILE, "unknown blob codec {}", static_cast<u32>(header->codec));
		}

		return decoded;
	}

	Result<std::vector<std::byte>> recompress_blob(std::span<const std::byte> blob, Codec codec, i32 level)
	{
		auto header{ read_blob_header(blob) };
		if (!header)
		{
			return std::unexpected(std::move(header).error());
		}

		auto decoded{ decode_blob(blob, header->type, header->type_version) };
		if (!decoded)
		{
			return std::unexpected(std::move(decoded).error());
		}

		return encode_blob(
			{ .type = header->type, .type_version = header->type_version, .asset_id = header->asset_id, .codec = codec, .level = level },
			decoded->payload
		);
	}
}
