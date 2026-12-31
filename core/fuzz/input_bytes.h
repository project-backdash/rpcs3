#pragma once

#include "require.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace pbd::fuzz
{
	// The fuzzer's bytes, taken from the front. Past the end every number reads as 0.
	class input_bytes
	{
		std::string_view rest;

	public:
		input_bytes(const std::uint8_t* data, std::size_t size)
			: rest(reinterpret_cast<const char*>(data), size)
		{
		}
		bool empty() const
		{
			return rest.empty();
		}
		std::string take(std::size_t count)
		{
			std::string taken(rest.substr(0, count));
			rest.remove_prefix(taken.size());
			return taken;
		}
		// Everything up to `mark`, which is taken too.
		std::string take_until(char mark)
		{
			const auto end = rest.find(mark);
			auto taken = take(end);
			next();
			return taken;
		}
		std::uint8_t next()
		{
			if (empty())
				return 0;
			const auto byte = static_cast<std::uint8_t>(rest.front());
			rest.remove_prefix(1);
			return byte;
		}
		// A little-endian number of `count` bytes.
		std::uint64_t number(unsigned count)
		{
			require(count <= 8);
			std::uint64_t out = 0;
			for (unsigned k = 0; k < count; ++k)
				out |= std::uint64_t{next()} << (8 * k);
			return out;
		}
		std::uint32_t word()
		{
			return static_cast<std::uint32_t>(number(4));
		}
		// A word that a reader is likely to look at: a small number, one close to `around`, the highest one or any.
		std::uint32_t word_near(std::uint32_t around)
		{
			const std::uint32_t first = next();
			if (first < 0x80)
				return first;
			if (first < 0xc0)
				return around + first - 0xa0;
			return first == 0xff ? ~std::uint32_t{0} : word();
		}
	};
} // namespace pbd::fuzz
