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

	// The rule this build runs, as recordings, streams and the options digest name it: 2 moves only the held fighter's
	// escape presses. The retired rule 1 is described with retired_version.
	inline constexpr u32 rule_version = 2;

	// What a replay or a watched game needs to run the rule as the session ran it: L per side, and whether landing options
	// counted as escapes (PBD_THROW_BREAK_TECH_ROLLS=1).
	struct lookahead_setting
	{
		std::array<u32, 2> lookahead{};
		bool tech_rolls = false;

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
		u16 mask = 0;          // the buttons the open windows read, and the directions while one reads them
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

		constexpr bool empty() const noexcept
		{
			return !used_held && !queued && std::all_of(early.begin(), early.end(), [](const std::array<u8, 4>& presses)
												{
													return presses == std::array<u8, 4>{};
												});
		}
		constexpr bool operator==(const escape_state&) const = default;
	};

	// One port's part of a tick's row; what the next step needs travels row to row, so a pause of any length needs no
	// older row.
	struct port_record
	{
		bool stepped = false;   // the port's input step ran this tick (the latch entry)
		bool loaded = false;    // and passed the word load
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
		lookahead_use use{};
		// The direction fields the scan sees (direction_fields), planned at the word load, and the stock ones the scan
		// entry replaced, which the scan exit puts back.
		bool view = false, view_written = false;
		u32 view_fields = 0, stock_fields = 0;
		// Carried from the last step that passed the word load, which replaces them: whether the fighter ran a move of the
		// opponent's moveset there, and the presses the rule tracks.
		bool in_hold = false;
		escape_state escape{};
		// The port's last earlier step: its tick, gate, blank, stock word, held mask, Practice word, L and whether it read
		// ahead.
		bool previous_known = false, previous_gate_open = false, previous_blanked = false, previous_read = false;
		u32 previous_step = 0;
		u16 previous_stock = 0, previous_held = 0, previous_practice_word = 0;
		u8 previous_ahead = 0;
	};

	// At tick t's input update: the port's earlier steps, from row t - 1 (null when that row is not held).
	void carry(port_record& now, const port_record* before, u32 tick) noexcept;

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
	constexpr bool lookahead_arrived(const port_record& before, u32 tick, u32 ahead, Arrived&& arrived)
	{
		if (!ahead)
			return true;
		const std::optional<u32> previous = before.stepped ? std::optional<u32>{tick - 1} : before.previous_known ? std::optional<u32>{before.previous_step} :
		                                                                                                            std::nullopt;
		return arrived(tick + ahead) && (!previous || arrived(*previous + ahead));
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
		u16 port = 0;
		u8 ahead = 0;
		u16 stock = 0;
		std::optional<u16> slot;          // the slot, where it differs from the stock word
		std::optional<u32> previous_held; // actor_field::previous_held, where it differs from what the game left there
		u32 previous_loaded = 0;          // the previous_held the step then loads
		std::optional<u32> view;          // the direction fields the scan sees
		lookahead_use use{};
		escape_state escape{};
		bool in_hold = false;
		// Buttons pressed in the word ahead and used now; buttons whose used copy rose in the stock word now; buttons whose
		// press rose there too early for the window that reads it now.
		u16 early = 0, masked = 0, missed = 0;

		constexpr bool writes() const noexcept
		{
			return slot || previous_held;
		}
		constexpr bool needed() const noexcept
		{
			return refusal || writes() || view || use.reads();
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
		use.uses_previous = true;
		use.previous_source = record.previous_step + ahead;
		const std::optional<u16> word = held_at(port, use.source), previous = held_at(port, use.previous_source);
		if (!word || !previous)
			return std::nullopt;
		use.word = *word & use.mask;
		use.previous_word = *previous & use.mask;
		return word_ahead{*word, static_cast<u16>(*word & ~*previous & view.buttons)};
	}

	// The word load: a press in the word ahead whose button an open window reads fires now, and its copy in the stock word is
	// masked; other presses in the stock word fire as without the rule, or miss where a window already reads them.
	template <typename Byte, typename Spans, typename Words>
	step_plan at_word_load(const Byte& byte, u32 address, u32 step_port, u32 tick, const std::array<u32, 2>& lookahead_of,
		const std::array<port_record, 2>& records, bool tech_rolls, Spans&& span_of, Words&& held_at)
	{
		step_plan plan;
		const auto known = read_actor_checked(byte, address);
		if (!known || !known->human)
			return plan;
		const actor_view& fighter = *known;
		plan.port = fighter.port;
		plan.stock = static_cast<u16>(read32(byte, slot_of(fighter.port)));
		const u32 current = read32(byte, address + actor_field::previous_held);
		plan.previous_loaded = current;
		// An alternate slot or an unreadable move cannot identify an escape. Keep this step's stock timing and start
		// its history afresh, using only guest state so every execution makes the same decision.
		if (step_port != fighter.port)
			return plan;
		const u32 ahead = lookahead_of[fighter.port];
		plan.ahead = static_cast<u8>(ahead);
		const port_record& record = records[fighter.port];
		lookahead_use& use = plan.use;
		use.no_fresh = current == no_fresh_mark;
		if (!ahead)
			return plan;
		plan.in_hold = fighter.move_moveset != fighter.moveset;
		plan.escape.base = tick;
		const move_span span = span_of(fighter.move, fighter.move_moveset);
		if (!span.readable)
			return plan;
		const escape_view view = escapes_at(fighter, span, tech_rolls, hold_continues(byte, address, fighter, span_of), ahead);
		// The first step with this L tracks from here and moves nothing: the session changes L only where nothing is tracked
		// (Practice's delay drops to 0 only off the fight).
		if (!record.previous_known || record.previous_ahead != ahead)
			return plan;
		const escape_state& before = record.escape;
		const u16 stock = plan.stock & escape_buttons;
		const u16 stock_rise = static_cast<u16>(stock & ~record.previous_stock);
		const std::optional<word_ahead> next = read_word_ahead(use, view, record, fighter.port, tick, ahead, held_at);
		if (!next)
		{
			plan.refusal = "throw_break_source_missing";
			return plan;
		}
		escape_state& after = plan.escape;
		u16 held = static_cast<u16>(plan.stock & ~escape_buttons), fired = 0, touched = 0;
		for (u32 button = 0; button < 4; ++button)
		{
			const u16 bit = button_bits[button];
			const u8 flag = static_cast<u8>(1u << button);
			const bool rose = stock_rise & bit;
			const bool window_reads = view.buttons & bit, ahead_press = next->pressed & bit;
			used_presses waiting(before, button);
			if (ahead_press)
				waiting.add(record.previous_step + ahead + 1, tick + ahead);
			const bool used = rose && waiting.copy_arrives(tick);
			after.early[button] = waiting.pending(tick);
			const bool missed = rose && !used && ((view.timed & bit) || view.continuing);
			const bool stock_press = rose && !used && !missed;
			const bool still = (stock & bit) && !rose;
			const bool used_held = used || missed || (still && (before.used_held & flag));
			const bool unused_held = (stock & bit) && !used_held;
			const bool queued = before.queued & flag;
			const u32 presses = u32{ahead_press} + u32{stock_press} + u32{queued};
			// A press of the stock word that fires in a window is held on its step, released or not in the word ahead by then;
			// from the next step the word ahead says.
			bool down = window_reads ? ((next->held & bit) || stock_press) : (stock & bit) != 0;
			if (queued)
				down = true;
			const bool fires = presses && !use.no_fresh;
			if (used_held)
				after.used_held = static_cast<u8>(after.used_held | flag);
			if (presses > 1 && !use.no_fresh)
				after.queued = static_cast<u8>(after.queued | flag);
			if (down)
				held = static_cast<u16>(held | bit);
			if (fires)
				fired = static_cast<u16>(fired | bit);
			if (window_reads || used || unused_held || used_held || queued)
				touched = static_cast<u16>(touched | bit);
			if (ahead_press)
				plan.early = static_cast<u16>(plan.early | bit);
			if (used)
				plan.masked = static_cast<u16>(plan.masked | bit);
			if (missed)
				plan.missed = static_cast<u16>(plan.missed | bit);
		}
		if (fired & view.timed)
			for (u32 button = 0; button < 4; ++button)
			{
				// The button is down in the word of tick + L and up in that of `tick`, so it was pressed in between.
				const u16 bit = button_bits[button];
				if ((view.timed & bit) && (next->held & bit) && !(stock & bit) && after.early[button] == std::array<u8, 4>{})
				{
					after.early[button][0] = static_cast<u8>((ahead - 1) << 4 | ahead);
					plan.early = static_cast<u16>(plan.early | bit);
				}
			}
		if (held != plan.stock)
			plan.slot = held;
		const bool previous_live = record.previous_gate_open && !record.previous_blanked;
		if (!use.no_fresh && previous_live)
		{
			const u32 wanted = (current & ~u32{touched}) | (held & ~fired & touched);
			if (wanted != current)
			{
				plan.previous_held = wanted;
				plan.previous_loaded = wanted;
			}
		}
		if (view.directions)
		{
			// The direction fields as the step builds them offline, from the held and changed directions of the word ahead.
			const u16 ahead_way = fighter.gate_open ? static_cast<u16>(next->held & direction_bits) : u16{0};
			const u16 previous_way = previous_live ? static_cast<u16>(use.previous_word & direction_bits) : u16{0};
			const u32 previous = use.no_fresh ? no_fresh_mark : previous_way;
			const u16 pressed = static_cast<u16>(ahead_way & ~previous);
			plan.view = direction_fields(ahead_way, pressed, previous, static_cast<u16>(1u << numpad(previous_way, fighter.facing)), fighter.facing);
		}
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
	template <typename Byte, typename Spans>
	const char* check_latch_entry(const Byte& byte, u32 address, u32 tick, std::array<port_record, 2>& records, bool tech_rolls,
		step_registers step, Spans&& span_of)
	{
		const auto known = read_actor_checked(byte, address);
		if (!known || !known->human)
			return nullptr;
		const actor_view& fighter = *known;
		port_record& record = records[fighter.port];
		if (!record.loaded)
		{
			const auto any = [](u16, u32) -> std::optional<u16>
			{
				return u16{0};
			};
			const step_plan unseen = at_word_load(byte, address, fighter.port, tick, {}, records, tech_rolls, span_of, any);
			record.stock = unseen.stock;
			record.ahead = unseen.ahead;
			record.escape = unseen.escape;
			record.in_hold = unseen.in_hold;
			return nullptr;
		}
		const u16 held = record.gate_open ? record.slot : u16{0};
		const bool blanked = step.held == 0 && step.pressed == 0 && read32(byte, game_mode) == practice_mode;
		record.blanked = blanked && held != 0;
		if (!record.writes)
			return nullptr;
		const u16 pressed = static_cast<u16>(held & ~record.previous_loaded);
		if (read32(byte, address + actor_field::previous_held) != record.previous_loaded || (!blanked && (step.held != held || step.pressed != pressed)))
			return "throw_break_model_mismatch";
		return nullptr;
	}

	// Whether both fighters run one loaded moveset, as a mirror match may; then only break windows count.
	template <typename Byte>
	constexpr bool shared_moveset(const Byte& byte)
	{
		const u32 left = read32(byte, pbd::replay_memory::actors + actor_field::moveset);
		const u32 right = read32(byte, pbd::replay_memory::actors + pbd::replay_memory::actor_stride + actor_field::moveset);
		return left && left == right;
	}
} // namespace pbd::throw_break
