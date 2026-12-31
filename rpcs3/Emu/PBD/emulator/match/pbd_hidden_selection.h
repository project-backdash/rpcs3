#pragma once

#include "Emu/PBD/core/match/pbd_selection_reader.h"

#include <optional>
#include <string>

// Reads what the steering needs (pbd_select_steering.h) from the running game.
namespace pbd::hidden_selection
{
	// The select screen's input call, which receives its work in r3 and the player records in r4, and that call's return
	// address; then the stage choice input handler, where state 13 dispatches.
	inline constexpr u32 select_input = 0xb0cf0, select_input_return = 0x5b3ec, stage_choice_handler = 0xb13a4;
	bool pinned_binary();
	std::optional<tables> read_native_tables(std::string* refusal = nullptr);
	std::optional<observation> read_native_observation(u32 role);

	// Only this reader knows the retail executable's memory layout.
	struct retail_reader
	{
		static bool pinned();
		static std::optional<tables> read_tables(std::string* refusal);
		std::optional<observation> operator()(u32 role) const;
	};
	using selection_pass = observation_pass<retail_reader>;
} // namespace pbd::hidden_selection
