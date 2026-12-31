#pragma once

#include "Emu/PBD/core/practice/pbd_throw_break_moves.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

// The rule's per-port look-ahead, what each port's ticks recorded, and the plan for each input step.
namespace pbd::throw_break
{
	// L, one port's look-ahead: the delay its words run with, while the rule is on and the port's word that many ticks
	// ahead is at hand when the tick runs. 0 never arms, so the port plays as stock. The rule compares two words of a step:
	// the stock word, which the port runs with its delay, and the word ahead, which the player holds now. A press in the
	// word ahead shows up as a copy in the stock word L ticks later.
	constexpr u32 lookahead(bool rule_on, bool ahead_known, std::optional<u32> delay) noexcept
	{
		return rule_on && ahead_known && delay ? *delay : 0;
	}

	// The largest delay a session runs (PBD_PEER_INPUT_DELAY and Practice's Input Delay Frames), so the largest L.
	inline constexpr u32 max_lookahead = 6;

	// Version 2 treated every move in the other bank as a hold. Only recordings and streams may select it.
	// Peers bind and compare options with the current version. Version 1 is described with retired_version.
	inline constexpr u32 bank_rule_version = 2;
	inline constexpr u32 rule_version = 3;

	// What a replay or a watched game needs to run the rule as the session ran it: L per side, and whether landing options
	// counted as escapes in a version 2 recording.
	struct lookahead_setting
	{
		std::array<u32, 2> lookahead{};
		bool tech_rolls = false;
		u32 version = rule_version;

		constexpr bool any() const noexcept
		{
			return lookahead[0] || lookahead[1];
		}
		constexpr bool operator==(const lookahead_setting&) const = default;
	};

	// The settings a replay runs with: the game start's from its first input, then each recorded round's from that round's
	// first input, so a set whose delay changes between rounds plays each round with its own L.
	class lookahead_rounds
	{
	public:
		// False for a value before the last one added, or out of range. A value from the same input as the last one replaces it.
		bool add(u32 from, const lookahead_setting& value) noexcept;
		lookahead_setting at(u32 offset) const noexcept;
		bool any() const noexcept;

	private:
		struct change
		{
			u32 from = 0;
			lookahead_setting value{};
		};
		std::array<change, 33> m_changes{}; // the game start and 32 rounds
		u32 m_count = 0;
	};

	// What one step read ahead, kept in the tick's row: confirmation compares the received words with the ones used, but
	// only in the bits the step used. Words are held masks; `word` and `previous_word` keep only those bits.
	struct lookahead_use
	{
		u16 mask = 0;          // active break choices, plus directions only for version 2
		bool no_fresh = false; // the game had marked the frame as having no fresh presses
		u32 source = 0;        // the tick whose word the step read ahead: tick + L
		u16 word = 0;
		bool uses_previous = false; // the previous step's word ahead, which shows what is pressed or changed in this one
		u32 previous_source = 0;
		u16 previous_word = 0;

		constexpr bool reads() const noexcept
		{
			return mask != 0;
		}
	};

	// A received word changes the tick when a bit the step used differs: a button or a direction an open window read.
	constexpr bool mispredicted(const lookahead_use& use, u16 word, u16 previous_word) noexcept
	{
		return use.reads() && ((word & use.mask) != use.word || (use.uses_previous && (previous_word & use.mask) != use.previous_word));
	}

	// Confirmation: a remote row that read ahead is final only once the other PC's words it used are usable, and wrong
	// as soon as one differs in a bit it used.
	template <typename Usable>
	constexpr bool sources_usable(const lookahead_use& use, Usable&& usable)
	{
		return !use.reads() || (usable(use.source) && (!use.uses_previous || usable(use.previous_source)));
	}

	template <typename Received>
	constexpr bool known_misprediction(const lookahead_use& use, Received&& received)
	{
		if (!use.reads())
			return false;
		const std::optional<u16> word = received(use.source);
		if (word && mispredicted(use, *word, use.previous_word))
			return true;
		const std::optional<u16> previous = use.uses_previous ? received(use.previous_source) : std::nullopt;
		return previous && mispredicted(use, use.word, *previous);
	}

	// The first row from `from` that cannot be confirmed: its own word is not usable (`unusable` is the first such row), or a
	// word its remote use read is not. `use_at(t)` is row t's record of the other PC's port.
	template <typename UseAt, typename Usable>
	constexpr u32 first_unconfirmed(u32 from, u32 unusable, UseAt&& use_at, Usable&& usable)
	{
		for (u32 t = from; t < unusable; ++t)
			if (!sources_usable(use_at(t), usable))
				return t;
		return unusable;
	}

	// The presses the rule tracks for one port between steps.
	struct escape_state
	{
		// Per button, the presses used from the word ahead whose copies in the stock word are still to come. Each is named by
		// the range of word indices its first held word may have, so a pause that skips steps still pairs each copy with its
		// press: the high half byte is the length of the range, the low one its end counted from `base` (used_presses).
		u32 base = 0;
		std::array<std::array<u8, 4>, 4> early{};
		// Bit masks of the four buttons: those the stock word holds although the press is used up, and those with a second
		// press waiting for the next step.
		u8 used_held = 0, queued = 0;
		// The game freezes a punch latch itself. A direct button command instead needs its first
		// choice remembered through the end of this window in this move.
		u16 decided_until = 0;
		// If the last window changed the held bits, the next ordinary step must compare those
		// bits with the prior delayed word, even when the press has already passed.
		u16 restore = 0;

		constexpr bool empty() const noexcept
		{
			return !restore && !decided_until && !used_held && !queued && std::all_of(early.begin(), early.end(), [](const std::array<u8, 4>& presses)
																			  {
																				  return presses == std::array<u8, 4>{};
																			  });
		}
		constexpr bool operator==(const escape_state&) const = default;
	};

	// Direct escape commands read the fresh and held nibbles at +0x6ba. Only the
	// cancel scan sees these bits early. History and the other buttons stay delayed.
	struct command_buttons
	{
		u8 mask = 0, value = 0;

		constexpr u16 apply(u16 current) const noexcept
		{
			// The matcher treats 0x4004 as a special case before reading the nibbles.
			return current == 0x4004 ? current : static_cast<u16>((current & ~mask) | (value & mask));
		}
	};

	// One port's part of a tick's row; what the next step needs travels row to row, so a pause of any length needs no
	// older row.
	struct port_record
	{
		bool stepped = false;   // the port's input step ran this tick (the latch entry)
		u8 loaded_side = 2;     // the fighter that loaded this slot, or neither fighter
		bool gate_open = false; // its life was not 0 at that step
		bool blanked = false;   // Practice blanked a word that held something: the step held and pressed nothing
		u16 held = 0;           // what the step held after the life gate (read at the latch entry): the next previous_held
		u16 stock = 0;          // the slot at the word load: the word the port runs this tick
		u8 ahead = 0;           // the L the word load ran with
		// What the word load left for the step: the slot, and the previous_held the step loads; `writes` when either differs from
		// what the game had there. The latch entry puts the stock word back.
		bool writes = false;
		u16 slot = 0;
		u32 previous_loaded = 0;
		// Practice: the word before Input Delay Frames, replaced wherever the delayed word is replaced after the delay, and the
		// delay that word waits.
		u16 practice_word = 0;
		u8 practice_delay = 0;
		// A replay or a watched game: the port's L and the tech-roll switch at this tick, from the recording or the stream.
		u8 lookahead = 0;
		bool tech_rolls = false;
		bool bank_rule = false; // Only version 2 playback uses the bank alone.
		lookahead_use use{};
		// Version 2 only. The direction fields the scan sees, planned at the word load, and the stock ones the scan
		// entry replaced, which the scan exit puts back.
		bool view = false, view_written = false;
		u32 view_fields = 0, stock_fields = 0;
		std::optional<u16> saved_buttons;
		// Last held move for following a direct link, and presses whose delayed copies are still pending.
		// Both travel with the tick so re-execution starts with the same history.
		u32 held_move = 0;
		u16 held_frame = 0;
		// A latch check sharing a move with a sequence must leave the command history at normal delay.
		std::optional<u8> scan_latch;
		command_buttons scan_buttons{};
		escape_state escape{};
		// The port's last earlier step: its tick, gate, blank, stock word, held mask, Practice word, L and whether it read
		// ahead.
		bool previous_known = false, previous_gate_open = false, previous_blanked = false, previous_read = false;
		u32 previous_step = 0;
		u16 previous_stock = 0, previous_held = 0, previous_practice_word = 0;
		u8 previous_ahead = 0;
		// The full mapped word at previous_step + previous_ahead, even if that step had no open window.
		std::optional<u16> previous_comparison;

		constexpr bool loaded() const noexcept
		{
			return loaded_side < 2;
		}

		// A bypassed word load may start a stock history, but cannot use another fighter's plan.
		constexpr bool can_latch(u32 address) const noexcept
		{
			return !loaded() || side_of(address) == loaded_side;
		}
	};

	// Scan entry and exit belong to the actor that loaded the slot, even if the port field has since changed.
	inline std::optional<u16> loaded_port(const std::array<port_record, 2>& records, u32 address) noexcept
	{
		if (const auto side = side_of(address))
			for (u16 port = 0; port < records.size(); ++port)
				if (records[port].loaded_side == *side)
					return port;
		return {};
	}

	// The latch is the first byte of a big-endian guest word. Keep all three adjacent bytes
	// when using the session's word-sized undo write.
	constexpr u32 latch_word(u32 current, u8 choice) noexcept
	{
		return (current & 0x00ffffffu) | (u32{choice} << 24);
	}

	// A scene barrier starts a new step history, whether or not this peer skipped ticks to align.
	void carry(port_record& now, const port_record* before, u32 tick, u32 segment_first = 0) noexcept;

	// Save the word when its input row runs, before a stream or rolling history can retire it.
	// A late remote word can be saved once usable. Predictions must still be looked up on each execution.
	template <typename Posted>
	void retain_comparison(port_record& record, u32 tick, Posted&& posted)
	{
		if (!record.previous_known || !record.previous_ahead || record.previous_comparison)
			return;
		const u32 source = record.previous_step + record.previous_ahead;
		if (source <= tick)
			record.previous_comparison = posted(source);
	}

	// The tick at which carry() starts a new history. The players' is their scene barrier. A replay or a watched game has none:
	// every tick outside a battle starts one there, so nothing of one game is still tracked when the next one's L is unknown.
	constexpr u32 history_start(bool playback, bool battle, u32 tick, u32 segment_first) noexcept
	{
		return playback && !battle ? tick : segment_first;
	}

	// Whether no moved press is still pending for the port at `tick`; only then can L change or a replay start a round
	// fresh.
	constexpr bool settled(const port_record& record) noexcept
	{
		return record.escape.empty();
	}

	// The same for the tick after `tick`, from tick `tick`'s record as far as its step has run.
	bool settled_after(const port_record& record, u32 tick) noexcept;

	// A lockstep row runs only once. A new window can open during its battle update even if the previous step had no
	// hold or window, so the row waits for the word L past it and the one L past its previous step.
	template <typename Arrived>
	constexpr bool lookahead_arrived(const port_record& before, u32 tick, u32 ahead, Arrived&& arrived, u32 segment_first = 0)
	{
		if (!ahead)
			return true;
		const bool known = before.stepped || before.previous_known;
		const u32 previous = before.stepped ? tick - 1 : before.previous_step;
		const bool retained = !before.stepped && before.previous_ahead == ahead && before.previous_comparison.has_value();
		return arrived(tick + ahead) && (tick == segment_first || !known || retained || arrived(previous + ahead));
	}

	// A replay or watched tick takes each port's recorded setting, changing only where the port is settled. Returns the
	// refusal, or null.
	const char* take_recorded(std::array<port_record, 2>& now, const std::array<port_record, 2>* before,
		const lookahead_setting& value, bool following) noexcept;

	// At the latch entry: the port's step ran, with the gate the step used (the step never writes actor_field::life) and
	// what it held.
	void note_step(port_record& now, const actor_view& fighter, u16 held) noexcept;

	// Practice's word before its delay at the port's step `step`: this tick's, or the previous step's.
	std::optional<u16> practice_word_at(const port_record& record, u32 tick, u32 step) noexcept;

	// What the word load writes and leaves for the next step. Unknown actor and move states keep stock timing; a word
	// needed by a known escape must be available before the step can run.
	struct step_plan
	{
		const char* refusal = nullptr;
		u32 actor = 0; // set only after both input words were read
		u16 port = 0;
		u8 ahead = 0;
		u16 stock = 0;
		std::optional<u16> slot;          // the slot, where it differs from the stock word
		std::optional<u32> previous_held; // actor_field::previous_held, where it differs from what the game left there
		u32 previous_loaded = 0;          // the previous_held the step then loads
		std::optional<u32> view;          // the direction fields the scan sees
		lookahead_use use{};
		escape_state escape{};
		u32 held_move = 0;
		u16 held_frame = 0;
		// A latch check sharing a move with a sequence must leave the command history at normal delay.
		std::optional<u8> scan_latch;
		command_buttons scan_buttons{};
		// Buttons pressed in the word ahead and used now; buttons whose used copy rose in the stock word now; buttons whose
		// press rose there too early for the window that reads it now.
		u16 early = 0, masked = 0, missed = 0;

		constexpr bool writes() const noexcept
		{
			return slot || previous_held;
		}
		constexpr bool needed() const noexcept
		{
			return refusal || writes() || view || scan_latch || scan_buttons.mask || use.reads();
		}
	};

	// The tick's record of what the word load did.
	void take_plan(port_record& record, const step_plan& plan) noexcept;

	// One button's presses that were used from the word ahead and whose copies in the stock word are still to come, as the
	// first and last word index of each.
	class used_presses
	{
	public:
		constexpr used_presses(const escape_state& before, u32 button) noexcept
		{
			for (const u8 each : before.early[button])
				if (each)
					add(before.base + (each & 0xf) - (each >> 4), before.base + (each & 0xf));
		}
		void add(u32 first, u32 last) noexcept;
		// The button rises in the stock word at `tick`: the copy of the oldest press it can belong to. False when there is none.
		bool copy_arrives(u32 tick) noexcept;
		// The presses still waiting after `tick`, as escape_state keeps them with that tick as its base.
		std::array<u8, 4> pending(u32 tick) const noexcept;

	private:
		std::array<std::pair<u32, u32>, 5> m_ranges{}; // four kept ones and the one of this step
		u32 m_count = 0;
		std::optional<u32> m_copied;
	};

	// What a step reads of the word ahead: the buttons and directions down in it, and the window's buttons pressed in it.
	struct word_ahead
	{
		u16 held = 0, pressed = 0;
	};

	// Reads the word ahead for the open windows and records in `use` what of it the step used. Nothing when one of the two
	// words is not at hand.
	template <typename Words>
	std::optional<word_ahead> read_word_ahead(
		lookahead_use& use, const escape_view& view, const port_record& record, u16 port, u32 tick, u32 ahead, Words&& held_at)
	{
		if (!view.any())
			return word_ahead{};
		use.mask = static_cast<u16>(view.buttons | (view.directions ? direction_bits : 0));
		use.source = tick + ahead;
		// A retained word is already final. Only a lookup can add a second dependency to confirmation.
		const bool retained = record.previous_ahead == ahead && record.previous_comparison.has_value();
		use.uses_previous = !retained;
		use.previous_source = record.previous_step + ahead;
		const std::optional<u16> word = held_at(port, use.source);
		const std::optional<u16> previous = retained ? record.previous_comparison : held_at(port, use.previous_source);
		if (!word || !previous)
			return std::nullopt;
		use.word = *word & use.mask;
		use.previous_word = *previous & use.mask;
		return word_ahead{*word, static_cast<u16>(*word & ~*previous & view.buttons)};
	}

	namespace recording_v2
	{
		void apply_recorded_word(step_plan& plan, const port_record& record, const actor_view& fighter, const escape_view& view,
			word_ahead next) noexcept;
	}

	struct press_window
	{
		u16 buttons = 0, last = 0;
		bool latch = false, history = false;
	};
	press_window break_at(const move_span& span, u16 frame, bool frozen) noexcept;
	void apply_break_press(step_plan& plan, const port_record& record, const press_window& window, word_ahead next) noexcept;

	// The word load: a press in the word ahead whose button an open window reads fires now, and its copy in the stock word is
	// masked; other presses in the stock word fire as without the rule, or miss where a window already reads them.
	template <typename Read, typename Spans, typename Words>
	step_plan at_word_load(const Read& read, u32 address, const actor_view& fighter, u32 step_port, u32 tick, const std::array<u32, 2>& lookahead_of,
		const std::array<port_record, 2>& records, bool tech_rolls, Spans&& span_of, Words&& held_at)
	{
		step_plan plan;
		if (!fighter.human)
			return plan;
		plan.port = fighter.port;
		u32 stock, current;
		if (!read(slot_of(fighter.port), stock) || !read(address + actor_field::previous_held, current))
			return plan;
		plan.actor = address;
		plan.stock = static_cast<u16>(stock);
		plan.previous_loaded = current;
		// An alternate slot cannot identify a press. An unreadable move cannot open a
		// window, but a press already used in a known hold still has a delayed copy.
		if (step_port != fighter.port)
			return plan;
		const u32 ahead = lookahead_of[fighter.port];
		plan.ahead = static_cast<u8>(ahead);
		const port_record& record = records[fighter.port];
		lookahead_use& use = plan.use;
		use.no_fresh = current == no_fresh_mark;
		if (!ahead)
			return plan;
		plan.escape.base = tick;
		const move_span span = span_of(fighter.move, fighter.move_moveset);
		if (!span.readable && record.bank_rule)
			return plan;
		if (record.bank_rule)
		{
			using namespace recording_v2;
			hold_status hold = hold_status::none;
			if (fighter.move_moveset != fighter.moveset)
				hold = hold_continues(read, address, fighter, span_of) ? hold_status::continuing : hold_status::held;
			const auto view = escapes_at(fighter, span, tech_rolls, hold, ahead);
			if (!record.previous_known || record.previous_ahead != ahead)
				return plan;
			const auto next = read_word_ahead(use, view, record, fighter.port, tick, ahead, held_at);
			if (!next)
				plan.refusal = "throw_break_source_missing";
			else
				apply_recorded_word(plan, record, fighter, view, *next);
			return plan;
		}

		// A paired class also identifies the victim when both fighters share a bank. A break
		// requirement on an ordinary reaction is insufficient evidence of a hold.
		if (span.readable && held_reaction(read, address, fighter, record.held_move))
		{
			plan.held_move = fighter.move;
			plan.held_frame = fighter.frame;
		}
		// The first step with this L tracks from here and moves nothing: the session changes L only where nothing is tracked
		// (Practice's delay drops to 0 only off the fight).
		if (!record.previous_known || record.previous_ahead != ahead)
			return plan;
		press_window window;
		if (plan.held_move && fighter.gate_open)
		{
			// Once a move is queued the scan cannot take another command. Only a complete
			// latch observation may open a window. Delayed copies still need masking.
			u32 queued;
			u8 wanted, latch = 0;
			if (read(address + actor_field::queued_move, queued) && !queued && read(address + actor_field::escape_wanted, wanted) &&
				(!wanted || read(address + actor_field::escape_latch, latch)))
				window = break_at(span, fighter.frame, latch != 0);
		}
		if (!window.buttons && record.escape.empty())
			return plan;
		if (window.last && record.held_move == fighter.move && record.held_frame <= fighter.frame &&
			record.escape.decided_until == window.last)
			plan.escape.decided_until = window.last;
		const u16 mask = plan.escape.decided_until ? u16{0} : window.buttons;
		const auto next = read_word_ahead(use, escape_view{mask}, record, fighter.port, tick, ahead, held_at);
		if (!next)
			plan.refusal = "throw_break_source_missing";
		else
			apply_break_press(plan, record, window, *next);
		return plan;
	}

	// What the step loaded, read at the latch entry: its held and pressed masks, set after the life gate (nothing on the
	// way writes either).
	struct step_registers
	{
		u16 held = 0, pressed = 0;
	};

	// At the latch entry: whether the step ran what the rule planned. A wrong model would change the game alike on both
	// PCs, where no hash sees it, so a mismatch refuses.
	template <typename Read>
	const char* check_latch_entry(const Read& read, u32 address, const actor_view& fighter, port_record& record, step_registers step)
	{
		if (!fighter.human)
			return nullptr;
		if (!record.loaded())
		{
			// The step can bypass the load hook. Its slot is still stock. Never carry an unknown word as neutral.
			u32 stock;
			if (!read(slot_of(fighter.port), stock))
			{
				record.stepped = false;
				return nullptr;
			}
			record.stock = static_cast<u16>(stock);
			record.ahead = 0;
			record.escape = {};
			record.held_move = 0;
			record.held_frame = 0;
			return nullptr;
		}
		const u16 held = record.gate_open ? record.slot : u16{0};
		u32 mode;
		record.blanked = held && !step.held && !step.pressed && read(game_mode, mode) && mode == practice_mode;
		if (!record.writes)
			return nullptr;
		const u16 pressed = static_cast<u16>(held & ~record.previous_loaded);
		u32 previous;
		if (!read(address + actor_field::previous_held, previous) || previous != record.previous_loaded ||
			(!record.blanked && (step.held != held || step.pressed != pressed)))
			return "throw_break_model_mismatch";
		return nullptr;
	}

	// A shared bank limits the older playback rule to explicit break requirements.
	template <typename Read>
	constexpr bool shared_moveset(const Read& read)
	{
		u32 left, right;
		return read(pbd::replay_memory::actors + actor_field::moveset, left) && left &&
		       read(pbd::replay_memory::actors + pbd::replay_memory::actor_stride + actor_field::moveset, right) && left == right;
	}
} // namespace pbd::throw_break
