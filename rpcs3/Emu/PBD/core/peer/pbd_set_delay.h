#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

namespace pbd::set_delay
{
	using u32 = std::uint32_t;
	using u16 = std::uint16_t;

	// The limits of a match's input delay, in frames. They differ by who names the delay.
	// A player: the launcher's Custom range, for this seat's delay, the other seat's and the floor.
	inline constexpr u32 max_delay = 5;
	// The game, when the delay is automatic: a slower path is left to rollback.
	inline constexpr u32 auto_top = 3;
	// A launch by PBD_PEER_INPUT_DELAY, and so the other seat's report. The throw break rule reads as far ahead.
	inline constexpr u32 launch_top = 6;
	// An automatic delay, and a fixed one below this, opens at this and takes its value at the opening apply. A lockstep
	// phase runs one tick per (one-way time / delay), so a lower one would slow the opening.
	inline constexpr u32 opening_delay = 4;

	// The automatic delay on a path whose smallest measured round trip is `smallest_us`, or of one with too few of them to
	// tell (docs/design/netcode-time-sync.md). `zero_allowed` when both PCs can afford the rollbacks of a game without delay.
	u32 automatic(std::optional<u32> smallest_us, bool zero_allowed) noexcept;

	// The opening agreement remains immutable. Both seats repeat their own current delay above the low byte so a late
	// opening packet cannot change a manual choice, and above that their recent deepest rollback + 1 (0: none reported),
	// which the other seat shows as the rollback its own delay causes. Bits 12..15 are separate:
	// measured replay capacity + 1, including on a fixed seat. Zero means no session measurement.
	constexpr u32 report(u32 agreement, u32 delay, u32 rollback = 0) noexcept
	{
		return agreement | ((delay + 1) << 8) | (std::min<u32>(rollback, 255) << 16);
	}

	constexpr u32 opening(u32 word) noexcept
	{
		return word & 255;
	}

	constexpr u32 current(u32 word) noexcept
	{
		const u32 value = (word >> 8) & 15;
		return value <= launch_top + 1 ? value : 0;
	}

	constexpr u32 with_capacity(u32 word, std::optional<u32> depth) noexcept
	{
		return (word & ~0xf000u) | (depth && *depth <= 8 ? (*depth + 1) << 12 : 0u);
	}

	constexpr std::optional<u32> capacity(u32 word) noexcept
	{
		const u32 value = (word >> 12) & 15;
		if (!value || value > 9)
			return {};
		return value - 1;
	}

	constexpr u32 rollback(u32 word) noexcept
	{
		return (word >> 16) & 255;
	}

	struct choice
	{
		u32 pending = 0; // delay + 1, or zero to keep the current setting
		bool held = false, intro = false;
		// The lowest selectable delay. A seat can ask for less than its throw lookahead before the next game
		// can apply it. A locked set (Ranked) never accepts a manual change.
		u32 floor = 0;
		bool locked = false;
		bool manual = false; // stays set after the queued request lands, even if the player cycles back
		bool bound = false;  // a held game remembers accepted changes across its binds

		u32 target(u32 delay) const noexcept
		{
			return pending ? std::max(pending - 1, floor) : delay;
		}

		// A new seat keeps its own opening agreement. Queue the previous hand choice against that opening.
		void bind(std::optional<u32> opening) noexcept;

		// The set panel's Left/Right and Select + Triangle: cycle from the floor up to shortcut_top and around.
		void step(u32 delay, int direction) noexcept;

		// The in-game menu asks for a value: kept between the floor and max_delay.
		void set(u32 delay, u32 value) noexcept;
		bool take_menu(u32 delay) noexcept;
		u16 shortcut(u16 word, u32 delay) noexcept;
		bool round(bool calling, u32& delay) noexcept;

	private:
		void queue(u32 delay, u32 next) noexcept;
	};

	struct board_view
	{
		u32 current = 0, target = 0, floor = 0;
		bool available = false, locked = false, seat = false;
		u32 side = 0; // this seat's side of the screen, where the menu opens
	};

	board_view load() noexcept;
	void publish(const board_view& value) noexcept;
	void request(u32 delay) noexcept;
	u32 take_request() noexcept;
	bool request_waiting() noexcept;

	// Clear the visible board and any request the last set ended before taking. Only the accepted hand
	// choice survives a return to standby and the next bind in the same held game.
	void reset(bool held_game = false) noexcept;
} // namespace pbd::set_delay
