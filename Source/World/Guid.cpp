#include "Guid.hpp"

#include <random>

namespace Rhapsody::World
{
	Guid Guid::generate()
	{
		thread_local std::mt19937_64 engine{ [] {
			std::random_device device{};
			std::seed_seq      seed{ device(), device(), device(), device(), device(), device(), device(), device() };
			return std::mt19937_64{ seed };
		}() };

		Guid guid{};
		do
		{
			guid.value = { .low = engine(), .high = engine() };
		}
		while (!guid.is_valid());

		return guid;
	}

	std::optional<Guid> Guid::parse(std::string_view text) noexcept
	{
		Guid guid{};
		if (!Assets::Hash128::from_hex(text, guid.value))
		{
			return std::nullopt;
		}
		return guid;
	}

	void Guid::read_text(const std::string& text) noexcept
	{
		value = parse(text).value_or(Guid{}).value;
	}
}
