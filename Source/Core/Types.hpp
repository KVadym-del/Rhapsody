#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace Rhapsody::Types
{
	using u8 = std::uint8_t;
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;

	using i8 = std::int8_t;
	using i16 = std::int16_t;
	using i32 = std::int32_t;
	using i64 = std::int64_t;

	using usize = std::size_t;
	using isize = std::ptrdiff_t;
	using uptr = std::uintptr_t;
	using iptr = std::intptr_t;

	using umax = std::uintmax_t;

	using uchar = unsigned char;
	using ushort = unsigned short;
	using uint = unsigned int;
	using ulong = unsigned long;

	using schar = signed char;
	using ishort = short;
	using ilong = long;

	using f32 = float;
	using f64 = double;

	static_assert(sizeof(f32) == 4 && std::numeric_limits<f32>::is_iec559, "f32 must be IEEE-754 binary32");
	static_assert(sizeof(f64) == 8 && std::numeric_limits<f64>::is_iec559, "f64 must be IEEE-754 binary64");
}

namespace Rhapsody
{
	using namespace Types;
}