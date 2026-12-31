#pragma once

#include "Emu/PBD/core/practice/pbd_dummy_move.h"
#include "Emu/PBD/core/practice/pbd_move_catalog.h"

namespace pbd::practice::dummy_move
{
	std::optional<std::vector<std::uint16_t>> command_words(const pbd::move_list::command& command);
	// The ordinary controller path buffers the first attack during the stock terminal window. Directional setup runs
	// before it; the first attack is held until the game accepts a transition. Pauses consume no input words.
	struct input_player
	{
		std::vector<std::uint16_t> words;
		u32 position = 0, first_attack = 0, port = 1;
		std::optional<u32> earliest;
		bool started = false, accepted = false, sent = false, permitted = false, has_attack = false;
		void stop()
		{
			*this = {};
		}
		bool active() const
		{
			return position < words.size();
		}
		// Direction frames already delivered are progress, even before the game can accept the first attack.
		bool stale(u32 elapsed, u32 limit) const noexcept
		{
			return active() && !(started && accepted) && elapsed > std::uint64_t{limit} + position;
		}
		bool arm(std::vector<std::uint16_t> input_sequence, u32 target);
		void recovery(u32 counter, u32 cursor, u32 first);
		void boundary(u32 counter, bool advanced, bool allowed);
		std::optional<std::uint16_t> input(u32 target);
	};
} // namespace pbd::practice::dummy_move
