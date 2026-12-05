#include "FileIO.hpp"
#include "FastIO.hpp"

#include <cstdio>
#include <memory>
#include <system_error>

#define XXH_INLINE_ALL
#include <xxhash.h>

namespace Rhapsody::Assets
{
	Result<Hash128> hash_file(const std::filesystem::path& path)
	{
		auto file{ FastIO::read(path) };
		if (!file)
		{
			return std::unexpected(std::move(file).error());
		}

		return hash_bytes(file->bytes());
	}

	constexpr std::string normalize_asset_string(std::string_view in)
	{
		// Split off "#fragment" first; it is never normalised.
		std::string_view fragment{};
		if (const auto hash{ in.find('#') }; hash != std::string_view::npos)
		{
			fragment = in.substr(hash);
			in = in.substr(0, hash);
		}

		constexpr auto is_sep{ [](char c) { return c == '/' || c == '\\'; } };
		const bool absolute{ !in.empty() && is_sep(in.front()) };

		std::vector<std::string_view> parts{};
		for (std::size_t i{ 0 }; i < in.size();)
		{
			std::size_t j{ i };
			while (j < in.size() && !is_sep(in[j]))
			{
				++j;
			}
			const std::string_view seg{ in.substr(i, j - i) };
			i = j + 1;

			if (seg.empty() || seg == ".")
			{
				continue;
			}
			if (seg == "..")
			{
				if (!parts.empty() && parts.back() != "..")
				{
					parts.pop_back();
				}
				else if (!absolute)
				{
					parts.push_back(seg);
				}
				continue;
			}
			parts.push_back(seg);
		}

		std::string out{ absolute ? "/" : "" };
		for (std::size_t k{ 0 }; k < parts.size(); ++k)
		{
			if (k != 0)
			{
				out += '/';
			}
			out += parts[k];
		}
		if (out.empty() && !in.empty())
		{
			out = ".";
		}

		out += fragment;
		return out;
	}

	std::filesystem::path normalize_asset_path(std::string_view path)
	{
		return normalize_asset_string(path);
	}
}
