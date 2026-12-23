#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace pbd::set_delay
{
	using u32 = std::uint32_t;
	using u16 = std::uint16_t;

	// A player's own delay can go up to the launcher's Custom range; Select + Triangle cycles no higher than shortcut_top.
	inline constexpr u32 max_delay = 5, shortcut_top = 3;

	// The opening agreement remains immutable. Both seats repeat their own current delay above the low byte so a late
	// opening packet cannot change a manual choice, and above that their recent deepest rollback + 1 (0: none reported),
	// which the other seat shows as the rollback its own delay causes.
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
		const u32 value = (word >> 8) & 255;
		return value <= 7 ? value : 0;
	}

	constexpr u32 rollback(u32 word) noexcept
	{
		return (word >> 16) & 255;
	}

	struct choice
	{
		u32 pending = 0; // delay + 1, or zero to keep the current setting
		bool held = false, intro = false;
		// The lowest delay a change may reach: the floor the launcher derived from the other PC's replay depth, raised to this
		// seat's throw-break lookahead while that rule is on (the word that many ticks ahead must already be fixed when a
		// throw escape is read). A locked set (Ranked) never changes.
		u32 floor = 0;
		bool locked = false;

		// The set panel's Left/Right and Select + Triangle: cycle from the floor up to shortcut_top and around.
		void step(u32 delay, int direction) noexcept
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

		// The in-game menu asks for a value: kept between the floor and max_delay.
		void set(u32 delay, u32 value) noexcept
		{
			if (locked)
				return;
			const u32 next = std::clamp(value, std::min(floor, max_delay), max_delay);
			pending = next == delay ? 0 : next + 1;
		}

		u16 shortcut(u16 word, u32 delay) noexcept
		{
			// Select + Triangle. Release Triangle before another step, even if Select is released first. A locked set leaves
			// Triangle to the game.
			constexpr u16 triangle = 0x0010;
			if (locked)
				return word;
			if (!(word & triangle))
				held = false;
			if (!held && (word & 0x0910) == 0x0110)
			{
				step(delay, 1);
				held = true;
			}
			return held ? static_cast<u16>(word & ~triangle) : word;
		}

		bool round(bool calling, u32& delay) noexcept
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
	};

	// What the in-game menu and the status line read of this PC's delay, written by the game thread whenever it changes,
	// whether or not the connection details are on; the menu's request comes back the same way.
	struct board_state
	{
		std::atomic<u32> current{0}, target{0}, floor{0}, available{0}, locked{0}, seat{0}, side{0};
		std::atomic<u32> request{0}; // delay + 1 the menu asked for; 0 for none
	};
	namespace detail
	{
		inline board_state board;
	}

	struct board_view
	{
		u32 current = 0, target = 0, floor = 0;
		bool available = false, locked = false, seat = false;
		u32 side = 0; // this seat's side of the screen, where the menu opens
	};

	inline board_view load() noexcept
	{
		constexpr auto r = std::memory_order_acquire;
		const auto& b = detail::board;
		return {b.current.load(r), b.target.load(r), b.floor.load(r), b.available.load(r) != 0, b.locked.load(r) != 0, b.seat.load(r) != 0,
			b.side.load(r)};
	}

	inline void publish(const board_view& value) noexcept
	{
		constexpr auto r = std::memory_order_release;
		auto& b = detail::board;
		b.current.store(value.current, r);
		b.target.store(value.target, r);
		b.floor.store(value.floor, r);
		b.locked.store(value.locked ? 1u : 0u, r);
		b.seat.store(value.seat ? 1u : 0u, r);
		b.side.store(value.side & 1, r);
		b.available.store(value.available ? 1u : 0u, r);
	}

	inline void request(u32 delay) noexcept
	{
		detail::board.request.store(delay + 1, std::memory_order_release);
	}

	inline u32 take_request() noexcept
	{
		return detail::board.request.exchange(0, std::memory_order_acq_rel);
	}

	inline bool request_waiting() noexcept
	{
		return detail::board.request.load(std::memory_order_acquire) != 0;
	}

	// A new run, or a held game's next set, starts with nothing of the last one: no delay to show, and no menu request the
	// last set ended before taking, which would otherwise change the next set's delay at its first boundary.
	inline void reset() noexcept
	{
		publish({});
		detail::board.request.store(0, std::memory_order_release);
	}
} // namespace pbd::set_delay
