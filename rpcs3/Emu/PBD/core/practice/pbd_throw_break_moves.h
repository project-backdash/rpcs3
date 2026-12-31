#pragma once

#include "Emu/PBD/core/practice/pbd_move_data.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

// What the throw break rule reads from the game: the probe addresses, the input words, the fighter as the rule sees it,
// and the walk over a move's cancels that finds its escape windows. The rule itself is in pbd_throw_break_rule.h.
namespace pbd::throw_break
{
	using u8 = std::uint8_t;
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;

	// The four points where the rule runs: the word load, where the input step takes the port's word; the latch entry, where
	// it has worked out what is held and pressed; and the entry and exit of the scan over the move's cancels.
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

	// The four buttons in the word, in the order the command fields number them (1, 2, 4 and 8), and the directions.
	inline constexpr std::array<u16, 4> button_bits{pad_bits::square, pad_bits::triangle, pad_bits::cross, pad_bits::circle};
	inline constexpr u16 escape_buttons = pad_bits::face;
	inline constexpr u16 direction_bits = pad_bits::directions;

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
	inline constexpr u16 system_buttons = pad_bits::select | pad_bits::start;

	constexpr bool keeps_fight_buttons(u16 mask) noexcept
	{
		return (mask & ~system_buttons) == 0;
	}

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
		{pad_bits::down | pad_bits::left, pad_bits::down, pad_bits::down | pad_bits::right, pad_bits::left, 0, pad_bits::right,
			pad_bits::up | pad_bits::left, pad_bits::up, pad_bits::up | pad_bits::right},
		{pad_bits::down | pad_bits::right, pad_bits::down, pad_bits::down | pad_bits::left, pad_bits::right, 0, pad_bits::left,
			pad_bits::up | pad_bits::right, pad_bits::up, pad_bits::up | pad_bits::left},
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
	u32 direction_fields(u16 held, u16 pressed, u32 previous, u16 old_held, u8 facing) noexcept;

	// Codes and bounds in move data that only the throw break rule needs, beside those of pbd_move_data.h.
	namespace moves
	{
		using move_data::cancel_end, move_data::group_jump, move_data::group_return, move_data::requirement_end;
		// A cancel's input sequence is matched against the command history.
		using move_data::first_sequence;
		inline constexpr u16 sequence_gap = 0x4000;
		// The loader sets option_unread on every cancel without a command, including the break cancels, whose requirement
		// reads the latch instead.
		using move_data::option_skipped, move_data::option_unread;
		// An extra word of class 0 with extra_landing marks a landing option: a tech roll, or an action from the ground.
		// They keep the input delay.
		inline constexpr u32 extra_class = move_data::entry_class, extra_landing = 0x10;
		// Only move_class describes the running move.
		inline constexpr u32 extra_pair = move_data::pair_holder, extra_held = move_data::pair_held;
		inline constexpr u32 requirement_stride = moveset_field::requirement_bytes;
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

	// One frame range of a move in which cancels read input, and which kinds they are.
	struct escape_window
	{
		u16 first = 0, last = 0;
		u8 buttons = 0;
		bool directions = false, breaks = false, landing = false, sequence = false;
		bool lockout = false;
	};

	// What one move's cancels read. Only version 2 combines separated checks and reads future links.
	// Its `follow_up` is the last frame the move can start another pair.
	struct move_span
	{
		bool readable = false; // false: a list ran past its bound, a group jump did not return, or too many windows
		u8 count = 0;
		u16 follow_up = 0;
		std::array<escape_window, 24> windows{};
	};

	template <typename Read, typename Decode>
	constexpr move_span walk_windows(const Read& read, u32 move, u32 moveset, Decode decode)
	{
		move_span span;
		u32 cancel;
		if (!read(move + move_field::cancels, cancel))
			return {};
		std::optional<u32> jump;
		for (u32 count = 0; count <= moves::max_cancels; ++count)
		{
			u16 head;
			if (!read(cancel, head))
				return {};
			if (head == moves::cancel_end)
			{
				span.readable = true;
				return span;
			}
			if (head == moves::group_jump)
			{
				u32 groups;
				u16 target;
				if (jump || !read(moveset + moveset_field::group_cancels, groups) || !read(cancel + cancel_field::target, target))
					return {};
				jump = cancel;
				cancel = groups + cancel_field::bytes * target;
				continue;
			}
			if (head == moves::group_return)
			{
				if (!jump)
					return {};
				cancel = *jump + cancel_field::bytes;
				jump.reset();
				continue;
			}
			u32 requirement;
			if (!read(cancel + cancel_field::requirements, requirement))
				return {};
			bool breaks = false;
			for (u32 at = 0;; ++at, requirement += moves::requirement_stride)
			{
				u16 id;
				if (!read(requirement, id))
					return {};
				if (id == moves::requirement_end)
					break;
				if (at == moves::max_requirements)
					return {};
				breaks = breaks || moves::is_break(id);
			}
			u16 option, code;
			u32 extra, kind = 0;
			if (!read(cancel + cancel_field::option, option) || !read(cancel + cancel_field::buttons, code) ||
				!read(cancel + cancel_field::extra, extra) || (extra && !read(extra, kind)) ||
				!decode(span, cancel, head, code, option, kind, breaks))
				return {};
			cancel += cancel_field::bytes;
		}
		return {};
	}

	// Only old recordings advance directions, sequence history, future links and optional landing commands.
	namespace recording_v2
	{
		template <typename Read>
		constexpr move_span span_of_move(const Read& read, u32 move, u32 moveset)
		{
			return walk_windows(read, move, moveset, [&](move_span& span, u32 cancel, u16 head, u16 code, u16 option, u32 kind, bool breaks)
				{
					if (!(option & moves::option_skipped) && (kind & moves::extra_class) == moves::extra_pair)
					{
						u16 start, last;
						if (!read(cancel + cancel_field::start, start) || !read(cancel + cancel_field::last, last))
							return false;
						span.follow_up = std::max({span.follow_up, last, static_cast<u16>(start ? start - 1 : 0)});
					}
					const bool command = head != 0 || code != 0;
					if (!(option & moves::option_skipped) && (breaks || (command && !(option & moves::option_unread))))
					{
						escape_window window;
						if (!read(cancel + cancel_field::first, window.first) || !read(cancel + cancel_field::last, window.last))
							return false;
						window.breaks = breaks;
						if (breaks)
							window.buttons = 0x3;
						else if (head >= moves::first_sequence)
						{
							u32 sequences, list;
							u16 frames, presses;
							if (!read(moveset + moveset_field::sequences, sequences))
								return false;
							const u32 sequence = sequences + 8 * u32{static_cast<u16>(head - moves::first_sequence)};
							if (!read(sequence, frames) || !read(sequence + 2, presses) || !read(sequence + 4, list) || presses > moves::max_sequence)
								return false;
							for (u32 at = 0; at < presses; ++at)
							{
								u16 buttons;
								if (!read(list + 4 * at + 2, buttons))
									return false;
								if (buttons != moves::sequence_gap)
									window.buttons |= moves::code_buttons(buttons);
							}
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
							return false;
						else
							span.windows[span.count++] = window;
					}
					return true;
				});
		}
	} // namespace recording_v2

	// Keep the command's own frame range. A break requirement reads the punch latch. Direct commands
	// take all listed buttons fresh, or one fresh and all held (0x2000). No direction or sequence is part
	// of such a command. The only use of a sequence here is to leave its command history alone.
	template <typename Read>
	constexpr move_span span_of_move(const Read& read, u32 move, u32 moveset)
	{
		return walk_windows(read, move, moveset, [&](move_span& span, u32 cancel, u16 head, u16 code, u16 option, u32 kind, bool breaks)
			{
				if ((option & moves::option_skipped) || (!breaks && (option & moves::option_unread)) ||
					(!(kind & moves::extra_class) && (kind & moves::extra_landing)))
					return true;
				escape_window window;
				if (!read(cancel + cancel_field::first, window.first) || !read(cancel + cancel_field::last, window.last))
					return false;
				if (head >= moves::first_sequence)
					window.sequence = true;
				else if (head)
					return true;
				else if (breaks && !code)
				{
					window.breaks = true;
					window.buttons = 3;
				}
				else if (!breaks)
				{
					// Plain 0x2001/2/3 switches between a mount and its guards. A restart on a wrong
				    // choice or the bomb's 0x1003 can close a break, but cannot open a window by itself.
					const u16 buttons = code & 15;
					window.lockout = kind == 0x401 || ((code & 0xfff0) == 0x1000 && code != 0x100f);
					if (!window.lockout && code != 0x100f)
					{
						if (code != buttons && code != (0x2000 | buttons))
							return true;
						if (buttons != 1 && buttons != 2 && buttons != 3 && buttons != 4 && buttons != 8 && buttons != 12)
							return true;
						if (kind == move_data::plain_entry && (code & 0x2000))
							return true;
					}
					window.buttons = static_cast<u8>(buttons);
				}
				else
					return true;
				for (u32 i = 0; i < span.count; ++i)
				{
					auto& prior = span.windows[i];
					if (prior.first == window.first && prior.last == window.last && prior.breaks == window.breaks &&
						prior.sequence == window.sequence && prior.lockout == window.lockout)
					{
						prior.buttons |= window.buttons;
						return true;
					}
				}
				if (span.count == span.windows.size())
					return false;
				span.windows[span.count++] = window;
				return true;
			});
	}

	// The spans of the moves seen in this game. Move data does not change within a game; cleared at every match start and
	// end, since the next game may load other banks at the same addresses.
	class span_cache
	{
	public:
		template <typename Read>
		move_span get(const Read& read, u32 move, u32 moveset, bool bank_rule = false)
		{
			if (!move || !moveset)
				return {};
			entry& slot = m_entries[(move >> 4) * 2654435761u >> 24];
			if (slot.move != move || slot.moveset != moveset || slot.bank_rule != bank_rule)
			{
				// Structural limits are stable for this move. A missing field says nothing about the move.
				bool complete = true;
				const auto field = [&](u32 at, auto& value)
				{
					complete = complete && read(at, value);
					return complete;
				};
				const auto span = bank_rule ? recording_v2::span_of_move(field, move, moveset) : span_of_move(field, move, moveset);
				if (!complete)
					return {};
				slot = {move, moveset, bank_rule, span};
			}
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
			bool bank_rule = false;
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

	// Only the two live actors can own a port's history. An incomplete view cannot identify a fighter.
	template <typename Read>
	constexpr std::optional<actor_view> read_actor_checked(const Read& read, u32 address)
	{
		actor_view view;
		u8 controller;
		u32 life;
		if (!side_of(address) || !read(address + actor_field::port, view.port) || view.port > 1 ||
			!read(address + actor_field::controller, controller) || !read(address + actor_field::frame, view.frame) ||
			!read(address + actor_field::move, view.move) || !read(address + actor_field::moveset, view.moveset) ||
			!read(address + actor_field::move_moveset, view.move_moveset) || !read(address + actor_field::life, life) ||
			!read(address + actor_field::input_facing, view.facing))
			return {};
		view.human = controller == 0;
		view.gate_open = life != 0;
		return view;
	}

	// What the rule moves at one step: the buttons an open window reads, those a window other than a sequence's reads,
	// whether the hold can go on, and whether directions are read.
	struct escape_view
	{
		u16 buttons = 0, timed = 0;
		bool continuing = false, directions = false;

		constexpr bool any() const noexcept
		{
			return buttons || directions;
		}
	};

	// A paired reaction starts a hold. Some holds restart in the same move or pass directly to another
	// move without a new pair. A new hit, a block or a landing in the same bank must end that chain.
	template <typename Read>
	bool held_reaction(const Read& read, u32 address, const actor_view& fighter, u32 previous)
	{
		u16 entry;
		if (!read(address + actor_field::move_class, entry))
			return false;
		if ((entry & moves::extra_class) == moves::extra_held)
			return true;
		if (!previous)
			return false;
		// A restart (0x0401) also occurs in ordinary crouch recovery. Only keep it on the very same hold.
		if (entry == 0x0401)
			return previous == fighter.move;
		if (entry != move_data::plain_entry)
			return false;
		if (previous == fighter.move)
			return true;

		// A mount can switch guards by command. A hold can also advance at the end of its animation.
		// Only follow an explicit, plain link within this bank. An alias returns to the fighter's own moves.
		const u32 bank = fighter.move_moveset;
		// The shared move walker uses out-of-range sentinels. A failed field invalidates the entire link.
		bool complete = true;
		const auto word = [&](u32 at)
		{
			u32 value = ~u32{0};
			complete = complete && read(at, value);
			return complete ? value : ~u32{0};
		};
		const auto half = [&](u32 at)
		{
			u16 value = 0xffff;
			complete = complete && read(at, value);
			return complete ? value : u16{0xffff};
		};
		if (!move_data::contains(bank, move_data::moves, previous, word))
			return false;
		const auto links = [&](u32 cancel)
		{
			const u16 target = half(cancel + cancel_field::target);
			return target < move_data::first_alias && move_data::target_move(bank, target, word) == fighter.move &&
			       move_data::enters_plainly(bank, cancel, word);
		};
		bool found = false;
		const u32 end = move_data::walk_cancels(bank, previous, word, half, [&](u32 cancel, u32)
			{
				found = links(cancel);
				return found;
			});
		return (found || (end && links(end))) && complete;
	}

	// Playback of the original bank rule only.
	namespace recording_v2
	{
		enum class hold_status
		{
			none,
			held,
			continuing,
		};

		// Explicit break requirements also work in a shared bank. Other commands require a hold, and
		// all four buttons count while the holder can still start a follow-up.
		escape_view escapes_at(const actor_view& fighter, const move_span& span, bool tech_rolls, hold_status hold, u32 ahead) noexcept;

		// Whether the hold at `address` can go on: the fighter runs the reaction the opponent's current move gave it, and
		// that move can still start another pair at its frame.
		template <typename Read, typename Spans>
		constexpr bool hold_continues(const Read& read, u32 address, const actor_view& fighter, Spans&& span_of)
		{
			const std::optional<u32> side = side_of(address);
			u16 entry, frame;
			if (!side || fighter.move_moveset == fighter.moveset || !read(address + actor_field::move_class, entry) ||
				(entry & moves::extra_class) != moves::extra_held)
				return false;
			const u32 other = pbd::replay_memory::actors + (1 - *side) * pbd::replay_memory::actor_stride;
			u32 move, bank;
			if (!read(other + actor_field::move_moveset, bank) || bank != fighter.move_moveset ||
				!read(other + actor_field::move_class, entry) || (entry & moves::extra_class) != moves::extra_pair ||
				!read(other + actor_field::move, move) || !read(other + actor_field::frame, frame))
				return false;
			const move_span span = span_of(move, bank);
			return span.readable && span.follow_up && frame <= span.follow_up;
		}
	} // namespace recording_v2
} // namespace pbd::throw_break
