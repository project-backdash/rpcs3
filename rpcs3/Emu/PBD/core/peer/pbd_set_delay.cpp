#include "Emu/PBD/core/peer/pbd_set_delay.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <atomic>
#include <cmath>

namespace pbd::set_delay
{
	namespace
	{
		// Select + Triangle and the set panel, which step through the usual delays and leave the rest of the range to the menu.
		constexpr u32 shortcut_top = 3;

		// The window sets this bit with its target. Taking the request clears only the bit, so a menu refresh
		// before the game publishes the step still sees the chosen value.
		constexpr u32 requested = 1u << 31;

		// What the in-game menu and the status line read of this PC's delay, written by the game thread whenever it changes,
		// whether or not the connection details are on. Only the window can mark a new target requested.
		struct board_state
		{
			std::atomic<u32> current{0}, target{0}, floor{0}, available{0}, locked{0}, seat{0}, side{0};
			std::atomic<u32> remembered{0}; // accepted hand choice + 1, independent of the set's opening and floor
		};

		board_state board;
	} // namespace

	u32 automatic(std::optional<u32> smallest_us, bool zero_allowed) noexcept
	{
		constexpr u32 zero_below_us = 50'000;
		constexpr double jitter_us = 4000.0, frame_us = 16667.0;
		if (!smallest_us)
			return 1;
		if (zero_allowed && *smallest_us < zero_below_us)
			return 0;
		// A word is late by half a round trip and the jitter. Of the frames that takes, one may be predicted.
		const auto late_frames = static_cast<u32>(std::ceil((*smallest_us / 2.0 + jitter_us) / frame_us));
		return std::clamp(late_frames - 1, 1u, auto_top);
	}

	void choice::bind(std::optional<u32> opening) noexcept
	{
		if (locked)
			return;
		// Clamp for this set before enabling writes. A higher floor here must not replace the saved choice.
		if (const u32 saved = board.remembered.load(std::memory_order_acquire))
		{
			manual = true;
			if (opening)
				set(*opening, saved - 1);
			else
				// A shared Auto opening sets the floor later. The first round call uses that floor.
				pending = saved;
		}
		bound = true;
	}

	void choice::queue(u32 delay, u32 next) noexcept
	{
		manual |= next != delay;
		pending = next == delay ? 0 : next + 1;
		if (bound && manual)
			board.remembered.store(next + 1, std::memory_order_release);
	}

	void choice::step(u32 delay, int direction) noexcept
	{
		if (locked)
			return;
		const u32 low = floor, top = std::max(floor, shortcut_top);
		const u32 from = pending ? pending - 1 : delay;
		u32 next = 0;
		if (from > top || from < low)
			next = direction > 0 ? low : top;
		else
			next = low + (from - low + (direction > 0 ? 1 : top - low)) % (top - low + 1);
		queue(delay, next);
	}

	void choice::set(u32 delay, u32 value) noexcept
	{
		if (locked)
			return;
		queue(delay, std::clamp(value, std::min(floor, max_delay), max_delay));
	}

	bool choice::take_menu(u32 delay) noexcept
	{
		const u32 asked = take_request();
		if (!asked)
			return false;
		// Several clicks can reach the window between two samples. Even if the last one returns
		// to the current value, it was the player's choice and ends automatic adjustments.
		if (!locked)
		{
			manual = true;
			set(delay, asked - 1);
		}
		return true;
	}

	u16 choice::shortcut(u16 word, u32 delay) noexcept
	{
		// Select + Triangle. Release Triangle before another step, even if Select is released first. A locked set leaves
		// Triangle to the game.
		constexpr u16 triangle = pad_bits::triangle, chord = pad_bits::select | triangle;
		if (locked)
			return word;
		if (!(word & triangle))
			held = false;
		if (!held && (word & (chord | pad_bits::start)) == chord)
		{
			step(delay, 1);
			held = true;
		}
		return held ? static_cast<u16>(word & ~triangle) : word;
	}

	bool choice::round(bool calling, u32& delay) noexcept
	{
		const bool apply = calling && !intro && pending && !locked;
		intro = calling;
		if (apply)
		{
			delay = std::max(pending - 1, floor);
			pending = 0;
		}
		return apply;
	}

	// Each display field is sampled independently. During an update the board can show parts of two decisions.
	board_view load() noexcept
	{
		constexpr auto r = std::memory_order_acquire;
		const auto& b = board;
		return {b.current.load(r), b.target.load(r) & ~requested, b.floor.load(r), b.available.load(r) != 0, b.locked.load(r) != 0, b.seat.load(r) != 0,
			b.side.load(r)};
	}

	void publish(const board_view& value) noexcept
	{
		constexpr auto r = std::memory_order_release;
		auto& b = board;
		b.current.store(value.current, r);
		// A concurrent click wins over a publication of the previous target.
		u32 target = b.target.load(std::memory_order_relaxed);
		if (!(target & requested))
			b.target.compare_exchange_strong(target, value.target, r);
		b.floor.store(value.floor, r);
		b.locked.store(value.locked ? 1u : 0u, r);
		b.seat.store(value.seat ? 1u : 0u, r);
		b.side.store(value.side & 1, r);
		b.available.store(value.available ? 1u : 0u, r);
	}

	void request(u32 delay) noexcept
	{
		board.target.store(requested | std::min(delay, max_delay), std::memory_order_release);
	}

	u32 take_request() noexcept
	{
		if (!request_waiting())
			return 0;
		const u32 target = board.target.fetch_and(~requested, std::memory_order_acq_rel);
		return target & requested ? (target & ~requested) + 1 : 0;
	}

	bool request_waiting() noexcept
	{
		return (board.target.load(std::memory_order_acquire) & requested) != 0;
	}

	void reset(bool held_game) noexcept
	{
		if (!held_game)
			board.remembered.store(0, std::memory_order_release);
		board.target.store(0, std::memory_order_release);
		publish({});
	}
} // namespace pbd::set_delay
