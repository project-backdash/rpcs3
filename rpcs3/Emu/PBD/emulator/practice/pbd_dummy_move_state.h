#pragma once

#include "Emu/PBD/core/practice/pbd_dummy_move_channel.h"
#include "Emu/PBD/core/practice/pbd_dummy_move_input.h"
#include "Emu/PBD/core/practice/pbd_move_catalog.h"
#include "pbd_practice_callback_owner.h"

#include <array>
#include <chrono>
#include <optional>

namespace pbd::practice::dummy_move
{
	// The dummy's fighter and the move list the game loaded for it.
	struct dummy_identity
	{
		u32 moveset = 0, fighter = 0, row = 0, move_list = 0, move_count = 0, port = 1;
		bool operator==(const dummy_identity&) const = default;
	};
	// On frame `counter` the dummy stood at frame `cursor` of a move it can act out of from frame `first`.
	struct recovery_reading
	{
		u32 counter = 0, cursor = 0, first = 0;
	};
	// What the log says about a reaction: chosen at a contact, its first input given, its move started by the game.
	enum class event_kind : u32
	{
		chosen,
		input_started,
		accepted
	};
	struct runtime
	{
		struct event
		{
			event_kind kind = event_kind::chosen;
			u32 counter = 0, id = 0, variant = 0, value = 0;
		};
		settings reactions; // the moves chosen for after a block and after a hit
		scheduler selections;
		contact_batch contacts;
		input_player play;
		std::optional<pbd::move_list::catalog> catalog;
		picker_catalog picker;
		dummy_identity identity;
		std::uint64_t generation = 0;
		u32 epoch = 0, counter = 0, contact_counter = 0;
		choice active_choice;
		std::array<event, 64> events{};
		u32 event_count = 0;
		std::optional<u32> prior_counter;
		std::optional<recovery_reading> recovery;
		settings configured;
		gate requested_gate, configured_gate;
		std::chrono::steady_clock::time_point next_publish{};
		bool live = false;
		bool react_allowed = false;
		bool start_reported = false;
	};

	using session_bank = callback_owner<runtime>;
} // namespace pbd::practice::dummy_move
