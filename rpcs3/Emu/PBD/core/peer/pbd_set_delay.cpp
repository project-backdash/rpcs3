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

		// What the in-game menu and the status line read of this PC's delay, written by the game thread whenever it changes,
		// whether or not the connection details are on; the menu's request comes back the same way.
		struct board_state
		{
			std::atomic<u32> current{0}, target{0}, floor{0}, available{0}, locked{0}, seat{0}, side{0};
			std::atomic<u32> request{0}; // delay + 1 the menu asked for; 0 for none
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
		pending = next == delay ? 0 : next + 1;
	}

	void choice::set(u32 delay, u32 value) noexcept
	{
		if (locked)
			return;
		const u32 next = std::clamp(value, std::min(floor, max_delay), max_delay);
		pending = next == delay ? 0 : next + 1;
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

	board_view load() noexcept
	{
		constexpr auto r = std::memory_order_acquire;
		const auto& b = board;
		return {b.current.load(r), b.target.load(r), b.floor.load(r), b.available.load(r) != 0, b.locked.load(r) != 0, b.seat.load(r) != 0,
			b.side.load(r)};
	}

	void publish(const board_view& value) noexcept
	{
		constexpr auto r = std::memory_order_release;
		auto& b = board;
		b.current.store(value.current, r);
		b.target.store(value.target, r);
		b.floor.store(value.floor, r);
		b.locked.store(value.locked ? 1u : 0u, r);
		b.seat.store(value.seat ? 1u : 0u, r);
		b.side.store(value.side & 1, r);
		b.available.store(value.available ? 1u : 0u, r);
	}

	void request(u32 delay) noexcept
	{
		board.request.store(delay + 1, std::memory_order_release);
	}

	u32 take_request() noexcept
	{
		return board.request.exchange(0, std::memory_order_acq_rel);
	}

	bool request_waiting() noexcept
	{
		return board.request.load(std::memory_order_acquire) != 0;
	}

	void reset() noexcept
	{
		publish({});
		board.request.store(0, std::memory_order_release);
	}
} // namespace pbd::set_delay
