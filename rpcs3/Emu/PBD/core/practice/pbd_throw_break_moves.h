#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// What the throw break rule reads from the game: the probe addresses, the fighter fields, and the walk over a move's
// cancels that finds its escape windows. The rule itself is in pbd_throw_break_rule.h.
namespace pbd::throw_break
{
	using u8 = std::uint8_t;
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;

	// The four points where the rule runs: the word load, the latch entry, and the cancel scan's entry and exit.
	inline constexpr u32 scan_entry = 0x19708;
	inline constexpr u32 scan_exit = 0x19718;
	inline constexpr u32 latch_entry = 0xecc94;
	inline constexpr u32 word_load = 0xed1d8;
	inline constexpr std::array<u32, 4> input_hook_sites{scan_entry, scan_exit, latch_entry, word_load};

	constexpr bool is_input_hook(u32 pc) noexcept
	{
		return std::find(input_hook_sites.begin(), input_hook_sites.end(), pc) != input_hook_sites.end();
	}

	// The held mask PBD's input update stores per port (mapped_mask of the injected word).
	inline constexpr u32 port_slots = game_address::held_masks;

	constexpr u32 slot_of(u16 port) noexcept
	{
		return port_slots + 4 * u32{port};
	}

	// previous_held on a frame without fresh presses.
	inline constexpr u32 no_fresh_mark = 0x7fffffff;

	// The game mode word; Practice (10) blanks a step's word under its input display controls.
	inline constexpr u32 game_mode = pbd::supported_game::game_mode_address;
	inline constexpr u32 practice_mode = pbd::supported_game::practice_mode;

	// The four buttons in the word, in the order the command fields number them (1, 2, 4 and 8), and the directions (up,
	// right, down and left from the top bit down).
	inline constexpr std::array<u16, 4> button_bits{0x0080, 0x0010, 0x0040, 0x0020};
	inline constexpr u16 escape_buttons = 0x00f0;
	inline constexpr u16 direction_bits = 0xf000;

	constexpr u16 word_buttons(u8 nibble) noexcept
	{
		u16 out = 0;
		for (u32 button = 0; button < 4; ++button)
			if (nibble & (1u << button))
				out = static_cast<u16>(out | button_bits[button]);
		return out;
	}

	// Start and Select are no fighter's input; masks applied after a word is frozen touch only them (session start, replay
	// controls), so live play, replays and watchers read the same buttons and directions ahead.
	inline constexpr u16 system_buttons = 0x0900;

	constexpr bool keeps_fight_buttons(u16 mask) noexcept
	{
		return (mask & ~system_buttons) == 0;
	}

	// The actor fields the rule reads, with the widths the game reads them.
	namespace actor
	{
		inline constexpr u32 port = 0x3c;               // u16
		inline constexpr u32 moveset = 0x50;            // u32, the fighter's own moveset
		inline constexpr u32 frame = 0x96;              // u16, the current move's frame
		inline constexpr u32 move_moveset = 0xbc;       // u32, the moveset the current move comes from (set by a grab)
		inline constexpr u32 move = 0xc4;               // u32, the current move record
		inline constexpr u32 controller = 0x1c0;        // u8, 0 for a human; side 1 keeps 1 in the bytes after it
		inline constexpr u32 facing = 0x1c4;            // u8, which way the step turns the stick
		inline constexpr u32 move_class = 0x15a;        // u16, the class word the current move was queued with
		inline constexpr u32 life = 0x6ac;              // u32, 16.16; the step zeroes held and pressed while it is 0
		inline constexpr u32 direction_held = 0x6bc;    // u16, 1 << the held direction's numpad digit
		inline constexpr u32 direction_changed = 0x6be; // u16, 1 << the digit it changed to, or 1 or 0x20
		inline constexpr u32 previous_held = 0x6c4;     // u32
	} // namespace actor

	// The fighter whose actor starts at `address`, or nothing for any other address.
	constexpr std::optional<u32> side_of(u32 address) noexcept
	{
		for (u32 side = 0; side < 2; ++side)
			if (address == pbd::replay_memory::actors + side * pbd::replay_memory::actor_stride)
				return side;
		return std::nullopt;
	}

	// The step's direction table: the numpad digits 1..9 of the held directions, per facing.
	inline constexpr std::array<std::array<u16, 9>, 2> numpad_table{{
		{0xc000, 0x4000, 0x6000, 0x8000, 0x0000, 0x2000, 0x9000, 0x1000, 0x3000},
		{0x6000, 0x4000, 0xc000, 0x2000, 0x0000, 0x8000, 0x3000, 0x1000, 0x9000},
	}};

	constexpr u32 numpad(u16 directions, u8 facing) noexcept
	{
		u32 digit = 5;
		for (u32 at = 0; at < 9; ++at)
			if (numpad_table[facing & 1][at] == (directions & direction_bits))
				digit = at + 1;
		return digit;
	}

	// The direction fields the step builds from held and pressed masks: direction_held high, direction_changed low.
	constexpr u32 direction_fields(u16 held, u16 pressed, u32 previous, u16 old_held, u8 facing) noexcept
	{
		const u16 held_way = held & direction_bits, before = static_cast<u16>(previous) & direction_bits;
		const u16 changed_way = (pressed & direction_bits) ? static_cast<u16>((held | pressed) & direction_bits) : held_way == before ? u16{0} :
		                                                                                                                                held_way;
		const u32 digit = numpad(held_way, facing);
		u32 changed = numpad(changed_way, facing);
		if (changed == 5)
			changed = (old_held & 0x20) || digit != 5 ? 0 : 5;
		u32 held_field = 1u << digit, changed_field = 1u << changed;
		const u32 extra = (held & 0x4 ? 0x2000u : 0u) | (held & 0x8 ? 0x4000u : 0u) | (pressed & 0x4 ? 0x800u : 0u) | (pressed & 0x8 ? 0x1000u : 0u);
		held_field |= extra;
		changed_field |= extra;
		return held_field << 16 | (changed_field & 0xffff);
	}

	// Move data as a loaded bank holds it: relocated, every reference an absolute guest address.
	namespace moves
	{
		inline constexpr u32 sequence_table = 0x1f0; // moveset header: the input sequences, 8 bytes each
		inline constexpr u32 group_table = 0x1b8;    // moveset header: the group cancel table
		inline constexpr u32 cancels = 0x14;         // move record: its first cancel
		inline constexpr u32 cancel_stride = 0x18;
		inline constexpr u32 cancel_buttons = 0x02; // u16; the direction half is the cancel's first halfword
		inline constexpr u32 cancel_requirements = 0x04;
		inline constexpr u32 cancel_group = 0x08;                     // u16: a group jump's group index
		inline constexpr u32 cancel_extra = 0x0c;                     // u32: the address of the cancel's extra word
		inline constexpr u32 cancel_first = 0x10, cancel_last = 0x12; // u16 frames, tested inclusively
		inline constexpr u32 cancel_start = 0x14;                     // u16: the frame from which the target commits
		inline constexpr u32 cancel_option = 0x16;                    // u16
		// Direction codes that steer the cancel scan; from first_sequence on they name an input sequence matched
		// against the command history.
		inline constexpr u16 cancel_end = 0x8000, group_jump = 0x8005, group_return = 0x8006, first_sequence = 0x8007;
		inline constexpr u16 sequence_gap = 0x4000;
		// Option 0x02 skips a cancel; 0x01 matches it without reading input. The loader sets 0x01 on every cancel
		// without a command, including the break cancels, whose requirement reads the latch instead.
		inline constexpr u16 option_skipped = 0x02, option_unread = 0x01;
		// An extra word of class 0 with extra_landing marks a landing option: a tech roll, or an action from the ground.
		// They keep the input delay.
		inline constexpr u32 extra_class = 0x3c00, extra_landing = 0x10;
		// Throw pair classes: a grab commits the holder's extra_pair move and the partner's extra_held reaction
		// together; only move_class describes the running move.
		inline constexpr u32 extra_pair = 0x1800, extra_held = 0x1c00;
		inline constexpr u32 requirement_stride = 4; // u16 id, u16 parameter
		inline constexpr u16 requirement_end = 327;
		inline constexpr u16 break_one = 106, break_two = 107, break_both = 108;
		// Bounds far above any shipped move's lists: a longer walk reads something that is not a move.
		inline constexpr u32 max_cancels = 1024, max_requirements = 64, max_sequence = 64;

		constexpr bool is_break(u16 id) noexcept
		{
			return id >= break_one && id <= break_both;
		}

		// The buttons a command's button half reads: fresh, held and released nibbles, or all four for the codes from
		// 0x4000 on (nothing fresh, nothing held, and the rest).
		constexpr u8 code_buttons(u16 code) noexcept
		{
			if (!code)
				return 0;
			if (code >= 0x4000)
				return 0xf;
			return static_cast<u8>((code | code >> 4 | code >> 8) & 0xf);
		}
	} // namespace moves

	template <typename Byte>
	constexpr u16 read16(const Byte& byte, u32 address)
	{
		return static_cast<u16>(byte(address) << 8 | byte(address + 1));
	}

	template <typename Byte>
	constexpr u32 read32(const Byte& byte, u32 address)
	{
		return u32{read16(byte, address)} << 16 | read16(byte, address + 2);
	}

	// One frame range of a move in which cancels read input, and which kinds they are.
	struct escape_window
	{
		u16 first = 0, last = 0;
		u8 buttons = 0;
		bool directions = false, breaks = false, landing = false, sequence = false;
	};

	// What one move's cancels read. Break cancels share one window, since the break latch keeps the first press until
	// the next commit; `follow_up` is the last frame the move can start another pair.
	struct move_span
	{
		bool readable = false; // false: a list ran past its bound, a group jump did not return, or too many windows
		u8 count = 0;
		u16 follow_up = 0;
		std::array<escape_window, 24> windows{};
	};

	template <typename Byte>
	constexpr move_span span_of_move(const Byte& byte, u32 move, u32 moveset)
	{
		move_span span;
		u32 cancel = read32(byte, move + moves::cancels);
		std::optional<u32> jump;
		for (u32 count = 0; count <= moves::max_cancels; ++count)
		{
			const u16 head = read16(byte, cancel);
			if (head == moves::cancel_end)
			{
				span.readable = true;
				return span;
			}
			if (head == moves::group_jump)
			{
				if (jump)
					return {};
				jump = cancel;
				cancel = read32(byte, moveset + moves::group_table) + moves::cancel_stride * read16(byte, cancel + moves::cancel_group);
				continue;
			}
			if (head == moves::group_return)
			{
				if (!jump)
					return {};
				cancel = *jump + moves::cancel_stride;
				jump.reset();
				continue;
			}
			u32 requirement = read32(byte, cancel + moves::cancel_requirements);
			bool breaks = false;
			for (u32 at = 0; read16(byte, requirement) != moves::requirement_end; ++at, requirement += moves::requirement_stride)
			{
				if (at == moves::max_requirements)
					return {};
				breaks = breaks || moves::is_break(read16(byte, requirement));
			}
			const u16 option = read16(byte, cancel + moves::cancel_option), code = read16(byte, cancel + moves::cancel_buttons);
			const u32 extra = read32(byte, cancel + moves::cancel_extra);
			const u32 kind = extra ? read32(byte, extra) : 0;
			if (!(option & moves::option_skipped) && (kind & moves::extra_class) == moves::extra_pair)
			{
				const u16 start = read16(byte, cancel + moves::cancel_start);
				span.follow_up = std::max({span.follow_up, read16(byte, cancel + moves::cancel_last), static_cast<u16>(start ? start - 1 : 0)});
			}
			const bool command = head != 0 || code != 0;
			if (!(option & moves::option_skipped) && (breaks || (command && !(option & moves::option_unread))))
			{
				escape_window window;
				window.first = read16(byte, cancel + moves::cancel_first);
				window.last = read16(byte, cancel + moves::cancel_last);
				window.breaks = breaks;
				if (breaks)
					window.buttons = 0x3;
				else if (head >= moves::first_sequence)
				{
					const u32 sequence = read32(byte, moveset + moves::sequence_table) + 8 * u32{static_cast<u16>(head - moves::first_sequence)};
					const u32 frames = read16(byte, sequence), presses = read16(byte, sequence + 2), list = read32(byte, sequence + 4);
					if (presses > moves::max_sequence)
						return {};
					for (u32 at = 0; at < presses; ++at)
						if (const u16 buttons = read16(byte, list + 4 * at + 2); buttons != moves::sequence_gap)
							window.buttons |= moves::code_buttons(buttons);
					// The matcher takes the earlier presses from the frames - 1 history entries before the newest.
					const u32 back = frames ? frames - 1 : 0;
					window.sequence = true;
					window.first = static_cast<u16>(window.first > back ? window.first - back : std::min<u32>(window.first, 1));
				}
				else
				{
					window.buttons = moves::code_buttons(code);
					window.directions = head != 0;
				}
				window.landing = !breaks && !(kind & moves::extra_class) && (kind & moves::extra_landing);
				escape_window* same = nullptr;
				for (u32 at = 0; at < span.count; ++at)
				{
					escape_window& each = span.windows[at];
					if (window.breaks ? each.breaks :
										each.first == window.first && each.last == window.last && each.directions == window.directions &&
											!each.breaks && each.landing == window.landing && each.sequence == window.sequence)
						same = &each;
				}
				if (same)
				{
					same->buttons |= window.buttons;
					same->first = std::min(same->first, window.first);
					same->last = std::max(same->last, window.last);
				}
				else if (span.count == span.windows.size())
					return {};
				else
					span.windows[span.count++] = window;
			}
			cancel += moves::cancel_stride;
		}
		return {};
	}

	// The spans of the moves seen in this game. Move data does not change within a game; cleared at every match start and
	// end, since the next game may load other banks at the same addresses.
	class span_cache
	{
	public:
		template <typename Byte>
		move_span get(const Byte& byte, u32 move, u32 moveset)
		{
			if (!move || !moveset)
				return {};
			entry& slot = m_entries[(move >> 4) * 2654435761u >> 24];
			if (slot.move != move || slot.moveset != moveset)
				slot = {move, moveset, span_of_move(byte, move, moveset)};
			return slot.span;
		}
		void clear() noexcept
		{
			m_entries = {};
		}

	private:
		struct entry
		{
			u32 move = 0, moveset = 0;
			move_span span{};
		};
		std::array<entry, 256> m_entries{};
	};

	// One fighter as the rule reads it.
	struct actor_view
	{
		bool human = false;
		u16 port = 0, frame = 0;
		u32 move = 0, moveset = 0, move_moveset = 0;
		bool gate_open = false;
		u8 facing = 0;
	};

	template <typename Byte>
	constexpr actor_view read_actor(const Byte& byte, u32 address)
	{
		actor_view view;
		view.human = byte(address + actor::controller) == 0;
		view.port = read16(byte, address + actor::port);
		view.frame = read16(byte, address + actor::frame);
		view.move = read32(byte, address + actor::move);
		view.moveset = read32(byte, address + actor::moveset);
		view.move_moveset = read32(byte, address + actor::move_moveset);
		view.gate_open = read32(byte, address + actor::life) != 0;
		view.facing = byte(address + actor::facing);
		return view;
	}

	// Actor initialization also runs the input step on other objects. Only the two live fighter records can own
	// a port's escape history; reject other addresses before reading their fields or changing that history.
	template <typename Byte>
	constexpr std::optional<actor_view> read_actor_checked(const Byte& byte, u32 address)
	{
		if (!side_of(address))
			return std::nullopt;
		const actor_view fighter = read_actor(byte, address);
		return fighter.port <= 1 ? std::optional<actor_view>{fighter} : std::nullopt;
	}

	// What the rule moves at one step: the buttons in K, those a non-sequence window reads, whether the hold can go on,
	// and whether directions are read.
	struct escape_view
	{
		u16 buttons = 0, timed = 0;
		bool continuing = false, directions = false;

		constexpr bool any() const noexcept
		{
			return buttons || directions;
		}
	};

	// K at the fighter's frame: every input window but landing options in the opponent's moveset, only break windows in
	// its own, and all four buttons while the hold can go on.
	constexpr escape_view escapes_at(const actor_view& fighter, const move_span& span, bool tech_rolls, bool continues, u32 ahead) noexcept
	{
		escape_view view;
		if (!fighter.human || !span.readable)
			return view;
		const bool held = fighter.move_moveset != fighter.moveset;
		u32 landing = 0x10000;
		for (u32 at = 0; at < span.count; ++at)
		{
			const escape_window& window = span.windows[at];
			if (window.landing && !tech_rolls)
				landing = std::min<u32>(landing, window.first);
			if (fighter.frame < window.first || fighter.frame > window.last || (!held && !window.breaks) || (window.landing && !tech_rolls))
				continue;
			const u16 buttons = word_buttons(window.buttons);
			view.buttons = static_cast<u16>(view.buttons | buttons);
			if (!window.sequence)
				view.timed = static_cast<u16>(view.timed | buttons);
			view.directions = view.directions || (window.directions && fighter.facing <= 1);
		}
		if (held && continues && fighter.frame + ahead < landing)
		{
			view.buttons = static_cast<u16>(view.buttons | escape_buttons);
			view.continuing = true;
		}
		return view;
	}

	// Whether the hold at `address` can go on: the fighter runs the reaction the opponent's current move gave it, and
	// that move can still start another pair at its frame.
	template <typename Byte, typename Spans>
	constexpr bool hold_continues(const Byte& byte, u32 address, const actor_view& fighter, Spans&& span_of)
	{
		const std::optional<u32> side = side_of(address);
		if (!side || fighter.move_moveset == fighter.moveset ||
			(read16(byte, address + actor::move_class) & moves::extra_class) != moves::extra_held)
			return false;
		const u32 other = pbd::replay_memory::actors + (1 - *side) * pbd::replay_memory::actor_stride;
		const actor_view holder = read_actor(byte, other);
		if (holder.move_moveset != fighter.move_moveset || (read16(byte, other + actor::move_class) & moves::extra_class) != moves::extra_pair)
			return false;
		const move_span span = span_of(holder.move, holder.move_moveset);
		return span.readable && span.follow_up && holder.frame <= span.follow_up;
	}
} // namespace pbd::throw_break
