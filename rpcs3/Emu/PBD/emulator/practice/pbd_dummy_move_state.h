#pragma once

#include "Emu/PBD/core/practice/pbd_dummy_move_channel.h"
#include "Emu/PBD/core/practice/pbd_dummy_move_input.h"
#include "pbd_practice_callback_owner.h"

#include <array>
#include <chrono>
#include <optional>

namespace pbd::practice::dummy_move
{
	struct runtime
	{
		struct event
		{
			u32 kind = 0, counter = 0, id = 0, variant = 0, value = 0;
		};
		channel link;
		scheduler selections;
		contact_batch contacts;
		input_player play;
		std::optional<pbd::move_list::catalog> catalog;
		picker_catalog picker;
		std::array<u32, 6> identity{};
		std::uint64_t generation = 0;
		u32 epoch = 0, port = 1, counter = 0, contact_counter = 0;
		choice active_choice;
		std::array<event, 64> events{};
		u32 event_count = 0;
		std::optional<u32> prior_counter;
		std::optional<std::array<u32, 3>> recovery;
		settings configured;
		gate requested_gate, configured_gate;
		std::chrono::steady_clock::time_point next_poll{}, next_publish{};
		bool live = false;
		bool react_allowed = false;
		bool start_reported = false;
	};

	using session_bank = callback_owner<runtime>;
} // namespace pbd::practice::dummy_move
