#pragma once

// Practice's in-game move list, opened over the menu to choose a Defense slot's move or Offense's reaction moves.

#include "Emu/PBD/core/practice/pbd_practice_limits.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace pbd::practice::move_list_view
{
	using u32 = std::uint32_t;

	// What the list chooses for: a Defense slot (its index) or Offense's reaction.
	inline constexpr u32 offense_target = slot_count;
	// Rows shown at once, and the most moves one choice holds.
	inline constexpr u32 visible_rows = 14, max_chosen = 64;

	struct row
	{
		u32 id = 0;
		std::string name, command;
		bool header = false, selectable = false;
		// The command as the overlay draws it, in arrow and button glyph tokens; empty for
		// a category title.
		std::string glyphs{};
	};

	struct state
	{
		bool open = false;
		u32 target = 0;
		std::vector<row> rows;
		// The ids that are on, ascending.
		std::vector<u32> chosen;
		// Whether Cross changed them. A slot or a reaction keeps what it had when the list was only looked at.
		bool changed = false;
		// The highlighted row (never a category title while a move exists) and the first row shown.
		u32 focus = 0, first = 0;

		bool on(u32 id) const
		{
			return std::binary_search(chosen.begin(), chosen.end(), id);
		}
		bool single_choice() const
		{
			return target < offense_target;
		}
		bool focusable(u32 at) const
		{
			return at < rows.size() && !rows[at].header;
		}
		// Opens on the first move that is on, or the first move.
		void open_on(u32 for_target, std::vector<row> list, std::vector<u32> current);
		// Up/Down: the next move either way, wrapping and passing over category titles.
		void step(bool down);
		// Left/Right: a page of moves, stopping at the ends.
		void page(bool down);
		// L1/R1: the first move of the next category, or of this one (then the one before) going back. Past the last
		// category Down goes to the last move.
		void category(bool down);
		// Cross: the highlighted move on or off. False when it cannot be (a move the dummy cannot perform, or the list full).
		bool toggle();
		// Keeps the highlighted row in view, with its category title when that fits.
		void scroll();
		// The name of the one move on, for a menu value.
		bool can_apply() const noexcept
		{
			return changed && chosen.size() <= max_chosen;
		}
		std::string chosen_name() const;
	};
} // namespace pbd::practice::move_list_view
