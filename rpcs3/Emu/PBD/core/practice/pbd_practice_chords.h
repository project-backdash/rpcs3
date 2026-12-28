#pragma once

// Practice's own buttons in the fight: what SELECT makes of the others, and START.

#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <cstddef>
#include <cstdint>

namespace pbd::practice::controls
{
	// SELECT is a modifier in the Practice fight, never game input: the live word is neutral while it is held, and a
	// chord's buttons stay withheld until released so lifting SELECT first makes no fresh press.
	struct select_modifier
	{
		// L3, R3 (SELECT+R3 restarts at the remembered position; an action on R3 must not follow it) and every digital2 button.
		static constexpr std::uint16_t buttons = pad_bits::digital2 | pad_bits::l3 | pad_bits::r3;
		std::uint16_t withheld = 0;

		// word: what would reach the game this frame. still_held: every other reading of the controller this frame, so a
		// button is only let through again once no reading still shows it down.
		std::uint16_t filter(std::uint16_t word, bool select_down, std::uint16_t still_held) noexcept;
	};

	// Cross pressed a moment before SELECT still means SELECT+Cross. Cross goes down first on many real presses of the
	// chord; those first frames have already reached the game, but the restart that follows replaces whatever they began.
	inline constexpr std::uint32_t late_select_frames = 2;
	struct chord_window
	{
		std::uint32_t cross_down_at = ~0u;

		// pad and pressed: the controller and its new presses at this boundary. Returns the presses the chord checks see.
		std::uint16_t update(std::uint16_t pad, std::uint16_t pressed, std::uint32_t boundary) noexcept;
	};

	// While recording, SELECT+Circle stops the take in either order; a Circle pressed just before SELECT belongs to the
	// chord and is left out of playback.
	struct record_stop
	{
		std::uint32_t circle_down_at = ~0u;
		std::size_t circle_from = 0;

		// pad and pressed: the controller and its new presses at this boundary. recorded: the frames the take holds so far.
		// Returns true at the boundary where the chord completes; tail receives the frames its early Circle reached.
		bool update(std::uint16_t pad, std::uint16_t pressed, std::uint32_t boundary, std::size_t recorded, std::size_t& tail) noexcept;
	};

	// SELECT with one of these restarts the fight: Cross at the centre, R3 at the remembered position, a direction at
	// that wall.
	inline constexpr std::uint16_t restart_buttons = pad_bits::cross | pad_bits::r3 | pad_bits::directions;

	// START opens the Practice menu. A press Practice cannot act on yet is kept while held, so a press right after a
	// restart is never lost; SELECT+START stays the Exit hold.
	struct menu_start
	{
		bool armed = false;

		// Returns true at the one boundary where the START press acts.
		bool update(bool start_down, bool start_pressed, bool select_down, bool restart_select, bool idle, bool ready) noexcept;
	};

	// A refused Restart stays pending for up to ten seconds, longer than any throw or cinematic, then is reported;
	// refusals that waiting cannot clear end it at once.
	inline constexpr std::uint32_t restart_retry_frames = 600;
} // namespace pbd::practice::controls
