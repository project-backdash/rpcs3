#pragma once

#include "Emu/PBD/core/practice/pbd_throw_break_moves.h"

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

// The rule's per-port look-ahead, what each port's ticks recorded, and the plan for each input step.
namespace pbd::throw_break
{
	// L for one port: the delay its words run with, while the rule is on and the port's word that many ticks ahead is at
	// hand when the tick runs. 0 never arms, so the port plays as stock.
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
		bool add(u32 from, const lookahead_setting& value) noexcept
		{
			if ((m_count && from < m_changes[m_count - 1].from) || value.lookahead[0] > max_lookahead || value.lookahead[1] > max_lookahead)
				return false;
			if (m_count && from == m_changes[m_count - 1].from)
			{
				m_changes[m_count - 1].value = value;
				return true;
			}
			if (m_count == m_changes.size())
				return false;
			m_changes[m_count++] = {from, value};
			return true;
		}
		lookahead_setting at(u32 offset) const noexcept
		{
			lookahead_setting value;
			for (u32 at = 0; at < m_count && m_changes[at].from <= offset; ++at)
				value = m_changes[at].value;
			return value;
		}
		bool any() const noexcept
		{
			return std::any_of(m_changes.begin(), m_changes.begin() + m_count, [](const change& each)
				{
					return each.value.any();
				});
		}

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
		u16 mask = 0;          // K's buttons, and the directions while a window reads them
		bool no_fresh = false; // the game had marked the frame as having no fresh presses
		u32 source = 0;        // the tick whose word the step read ahead: tick + L
		u16 word = 0;
		bool uses_previous = false; // the previous step's word ahead, against which A's presses and direction changes count
		u32 previous_source = 0;
		u16 previous_word = 0;

		constexpr bool reads() const noexcept
		{
			return mask != 0;
		}
	};

	// A received word changes the tick when a bit the step used differs: a button of K, or a direction a window read.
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

	// The presses the rule tracks for one port between steps, each named by the range of word indices its first held
	// word may have, so a pause that skips steps still pairs each copy with its press.
	struct escape_state
	{
		u32 base = 0;
		std::array<std::array<u8, 4>, 4> early{};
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
	constexpr void carry(port_record& now, const port_record* before, u32 tick) noexcept
	{
		if (!before)
			return;
		now.in_hold = before->in_hold;
		now.escape = before->escape;
		now.previous_known = before->stepped || before->previous_known;
		if (!before->stepped)
		{
			now.previous_step = before->previous_step;
			now.previous_gate_open = before->previous_gate_open;
			now.previous_blanked = before->previous_blanked;
			now.previous_stock = before->previous_stock;
			now.previous_held = before->previous_held;
			now.previous_practice_word = before->previous_practice_word;
			now.previous_ahead = before->previous_ahead;
			now.previous_read = before->previous_read;
			return;
		}
		now.previous_step = tick - 1;
		now.previous_gate_open = before->gate_open;
		now.previous_blanked = before->blanked;
		now.previous_stock = before->stock;
		now.previous_held = before->held;
		now.previous_practice_word = before->practice_word;
		now.previous_ahead = before->ahead;
		now.previous_read = before->use.reads();
	}

	// Whether no moved press is still pending for the port at `tick`; only then can L change or a replay start a round
	// fresh.
	constexpr bool settled(const port_record& record) noexcept
	{
		return record.escape.empty();
	}

	// The same for the tick after `tick`, from tick `tick`'s record as far as its step has run.
	constexpr bool settled_after(const port_record& record, u32 tick) noexcept
	{
		port_record next;
		carry(next, &record, tick + 1);
		return settled(next);
	}

	// A lockstep row runs only once. A new window can open during its battle update even if the previous step had no
	// hold or window, so wait for the word L past every row and its previous step before admitting the row.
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
	constexpr const char* take_recorded(std::array<port_record, 2>& now, const std::array<port_record, 2>* before, u32 tick,
		const lookahead_setting& value, bool following) noexcept
	{
		static_cast<void>(tick);
		for (u32 port = 0; port < 2; ++port)
		{
			now[port].lookahead = static_cast<u8>(value.lookahead[port]);
			now[port].tech_rolls = value.tech_rolls;
			const bool changed = before && ((*before)[port].lookahead != now[port].lookahead || (*before)[port].tech_rolls != now[port].tech_rolls);
			if (following && changed && !settled(now[port]))
				return "throw_break_lookahead_change_pending";
		}
		return nullptr;
	}

	// At the latch entry: the port's step ran, with the gate the step used (the step never writes actor::life) and what it
	// held.
	constexpr void note_step(port_record& now, const actor_view& fighter, u16 held) noexcept
	{
		now.stepped = true;
		now.gate_open = fighter.gate_open;
		now.held = held;
	}

	// Practice's word before its delay at the port's step `step`: this tick's, or the previous step's.
	constexpr std::optional<u16> practice_word_at(const port_record& record, u32 tick, u32 step) noexcept
	{
		if (step == tick)
			return record.practice_word;
		if (record.previous_known && step == record.previous_step)
			return record.previous_practice_word;
		return std::nullopt;
	}

	// What the word load writes and leaves for the next step. Unknown actor and move states keep stock timing; a word
	// needed by a known escape must be available before the step can run.
	struct step_plan
	{
		const char* refusal = nullptr;
		u16 port = 0;
		u8 ahead = 0;
		u16 stock = 0;
		std::optional<u16> slot;          // the slot, where it differs from the stock word
		std::optional<u32> previous_held; // actor::previous_held, where it differs from what the game left there
		u32 previous_loaded = 0;          // the previous_held the step then loads
		std::optional<u32> view;          // the direction fields the scan sees
		lookahead_use use{};
		escape_state escape{};
		bool in_hold = false;
		// Buttons pressed in A and used now; buttons whose used copy rose in S now; buttons whose press rose in S too early
		// for the window that reads it now.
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
	constexpr void take_plan(port_record& record, const step_plan& plan) noexcept
	{
		record.loaded = true;
		record.stock = plan.stock;
		record.ahead = plan.ahead;
		record.use = plan.use;
		record.escape = plan.escape;
		record.in_hold = plan.in_hold;
		record.writes = plan.writes();
		record.slot = plan.slot.value_or(plan.stock);
		record.previous_loaded = plan.previous_loaded;
		record.view = plan.view.has_value();
		record.view_fields = plan.view.value_or(0);
	}

	// The word load: a press seen in A while its button is in K fires now and its copy in S is masked; other rises in S
	// fire as without the rule, or miss where a window already reads them.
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
		const u32 current = read32(byte, address + actor::previous_held);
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
		u16 ahead_word = 0, ahead_rise = 0;
		if (view.any())
		{
			use.mask = static_cast<u16>(view.buttons | (view.directions ? direction_bits : 0));
			use.source = tick + ahead;
			use.uses_previous = true;
			use.previous_source = record.previous_step + ahead;
			const std::optional<u16> word = held_at(fighter.port, use.source), previous = held_at(fighter.port, use.previous_source);
			if (!word || !previous)
			{
				plan.refusal = "throw_break_source_missing";
				return plan;
			}
			use.word = *word & use.mask;
			use.previous_word = *previous & use.mask;
			ahead_word = *word;
			ahead_rise = static_cast<u16>(*word & ~*previous & view.buttons);
		}
		escape_state& after = plan.escape;
		u16 held = static_cast<u16>(plan.stock & ~escape_buttons), fired = 0, touched = 0;
		for (u32 button = 0; button < 4; ++button)
		{
			const u16 bit = button_bits[button];
			const u8 flag = static_cast<u8>(1u << button);
			// The used presses as word-index ranges; a rise in S is the copy of the oldest range it meets.
			const bool rose = stock_rise & bit;
			const bool in_k = view.buttons & bit, ahead_press = in_k && (ahead_rise & bit);
			std::array<std::pair<u32, u32>, 5> presses_used{};
			u32 count = 0;
			for (const u8 each : before.early[button])
				if (each)
					presses_used[count++] = {before.base + (each & 0xf) - (each >> 4), before.base + (each & 0xf)};
			if (ahead_press)
				presses_used[count++] = {record.previous_step + ahead + 1, tick + ahead};
			u32 oldest = count;
			for (u32 at = 0; at < count; ++at)
				if (rose && presses_used[at].first <= tick && (oldest == count || presses_used[at].second < presses_used[oldest].second))
					oldest = at;
			const bool used = oldest != count;
			std::array<u8, 4> pending{};
			for (u32 at = 0, kept = 0; at < count && kept < 4; ++at)
				if (at != oldest && presses_used[at].second > tick)
				{
					const u32 first = std::max(presses_used[at].first, tick + 1);
					pending[kept++] = static_cast<u8>((presses_used[at].second - first) << 4 | (presses_used[at].second - tick));
				}
			after.early[button] = pending;
			const bool missed = rose && !used && ((view.timed & bit) || view.continuing);
			const bool stock_press = rose && !used && !missed;
			const bool still = (stock & bit) && !rose;
			const bool used_held = used || missed || (still && (before.used_held & flag));
			const bool unused_held = (stock & bit) && !used_held;
			const bool queued = before.queued & flag;
			const u32 presses = u32{ahead_press} + u32{stock_press} + u32{queued};
			// A press from S that fires in K is held on its step, released or not in A by then; from the next step A says.
			bool down = in_k ? ((ahead_word & bit) || stock_press) : (stock & bit) != 0;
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
			if (in_k || used || unused_held || used_held || queued)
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
				// A holds the button at tick + L and S does not at tick, so the press is in words (tick, tick + L].
				const u16 bit = button_bits[button];
				if ((view.timed & bit) && (ahead_word & bit) && !(stock & bit) && after.early[button] == std::array<u8, 4>{})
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
			// The direction fields as the step builds them offline, from A's held and changed directions.
			const u16 ahead_way = fighter.gate_open ? static_cast<u16>(ahead_word & direction_bits) : u16{0};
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
	const char* check_latch_entry(const Byte& byte, u32 address, u32 tick, const std::array<u32, 2>&,
		std::array<port_record, 2>& records, bool tech_rolls, step_registers step, Spans&& span_of)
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
		if (read32(byte, address + actor::previous_held) != record.previous_loaded || (!blanked && (step.held != held || step.pressed != pressed)))
			return "throw_break_model_mismatch";
		return nullptr;
	}

	// Whether both fighters run one loaded moveset, as a mirror match may; then only break windows count.
	template <typename Byte>
	constexpr bool shared_moveset(const Byte& byte)
	{
		const u32 left = read32(byte, pbd::replay_memory::actors + actor::moveset);
		const u32 right = read32(byte, pbd::replay_memory::actors + pbd::replay_memory::actor_stride + actor::moveset);
		return left && left == right;
	}
} // namespace pbd::throw_break
