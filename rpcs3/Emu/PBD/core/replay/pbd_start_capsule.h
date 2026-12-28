#pragma once

#include <cstddef>

// What the start of a game may hold as JSON, in a recording, a set's event or a spectator's files.
namespace pbd::start_capsule
{
	inline constexpr std::size_t max_nodes = 16384;
	// Its longest text: the game's memory in hex. A whole start also travels as one string, inside a paired start.
	inline constexpr std::size_t max_string_bytes = 65536;
} // namespace pbd::start_capsule
