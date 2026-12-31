#pragma once

// The input script (PBD_UPDATE_TAPE): both ports' buttons for a fixed number of the game's input updates. An update is not
// always a frame of a fight.

#include <cstddef>
#include <cstdint>
#include <istream>
#include <vector>

namespace pbd
{
	inline constexpr std::size_t update_script_max_bytes = 64 * 1024;

	// Avoid STL exception inheritance across RPCS3's differing _HAS_EXCEPTIONS units.
	struct update_script_error
	{
		// The setup refusal the launcher reads; the sentence is only logged.
		const char* code;
		const char* message;
	};

	struct update_inputs
	{
		std::uint16_t p1 = 0;
		std::uint16_t p2 = 0;
	};

	std::vector<update_inputs> parse_update_script(std::istream& input);
} // namespace pbd
