#include "Emu/PBD/core/practice/pbd_throw_break_rule.h"

namespace pbd::throw_break
{
	bool lookahead_rounds::add(u32 from, const lookahead_setting& value) noexcept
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

	lookahead_setting lookahead_rounds::at(u32 offset) const noexcept
	{
		lookahead_setting value;
		for (u32 at = 0; at < m_count && m_changes[at].from <= offset; ++at)
			value = m_changes[at].value;
		return value;
	}

	bool lookahead_rounds::any() const noexcept
	{
		return std::any_of(m_changes.begin(), m_changes.begin() + m_count, [](const change& each)
			{
				return each.value.any();
			});
	}

	void carry(port_record& now, const port_record* before, u32 tick, u32 segment_first) noexcept
	{
		if (!before || tick == segment_first)
			return;
		now.held_move = before->held_move;
		now.held_frame = before->held_frame;
		now.escape = before->escape;
		now.previous_known = before->stepped || before->previous_known;
		if (!before->stepped)
		{
			now.previous_step = before->previous_step;
			now.previous_comparison = before->previous_comparison;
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

	bool settled_after(const port_record& record, u32 tick) noexcept
	{
		port_record next;
		carry(next, &record, tick + 1);
		return settled(next);
	}

	const char* take_recorded(std::array<port_record, 2>& now, const std::array<port_record, 2>* before,
		const lookahead_setting& value, bool following) noexcept
	{
		for (u32 port = 0; port < 2; ++port)
		{
			now[port].lookahead = static_cast<u8>(value.lookahead[port]);
			now[port].tech_rolls = value.tech_rolls;
			now[port].bank_rule = value.version == bank_rule_version;
			const bool changed = before && ((*before)[port].lookahead != now[port].lookahead || (*before)[port].tech_rolls != now[port].tech_rolls ||
											   (*before)[port].bank_rule != now[port].bank_rule);
			if (following && changed && !settled(now[port]))
				return "throw_break_lookahead_change_pending";
		}
		return nullptr;
	}

	void note_step(port_record& now, const actor_view& fighter, u16 held) noexcept
	{
		now.stepped = true;
		now.gate_open = fighter.gate_open;
		now.held = held;
	}

	std::optional<u16> practice_word_at(const port_record& record, u32 tick, u32 step) noexcept
	{
		if (step == tick)
			return record.practice_word;
		if (record.previous_known && step == record.previous_step)
			return record.previous_practice_word;
		return std::nullopt;
	}

	void take_plan(port_record& record, const step_plan& plan) noexcept
	{
		const auto side = side_of(plan.actor);
		if (!side)
			return;
		record.loaded_side = static_cast<u8>(*side);
		record.stock = plan.stock;
		record.ahead = plan.ahead;
		record.use = plan.use;
		record.escape = plan.escape;
		record.held_move = plan.held_move;
		record.held_frame = plan.held_frame;
		record.scan_latch = plan.scan_latch;
		record.scan_buttons = plan.scan_buttons;
		record.writes = plan.writes();
		record.slot = plan.slot.value_or(plan.stock);
		record.previous_loaded = plan.previous_loaded;
		record.view = plan.view.has_value();
		record.view_fields = plan.view.value_or(0);
	}

	void used_presses::add(u32 first, u32 last) noexcept
	{
		m_ranges[m_count++] = {first, last};
	}

	bool used_presses::copy_arrives(u32 tick) noexcept
	{
		std::optional<u32> oldest;
		for (u32 at = 0; at < m_count; ++at)
			if (m_ranges[at].first <= tick && (!oldest || m_ranges[at].second < m_ranges[*oldest].second))
				oldest = at;
		m_copied = oldest;
		return oldest.has_value();
	}

	std::array<u8, 4> used_presses::pending(u32 tick) const noexcept
	{
		std::array<u8, 4> out{};
		for (u32 at = 0, kept = 0; at < m_count && kept < out.size(); ++at)
			if (at != m_copied && m_ranges[at].second > tick)
			{
				const u32 first = std::max(m_ranges[at].first, tick + 1);
				out[kept++] = static_cast<u8>((m_ranges[at].second - first) << 4 | (m_ranges[at].second - tick));
			}
		return out;
	}

	press_window break_at(const move_span& span, u16 frame, bool frozen) noexcept
	{
		press_window result;
		u8 choices = 0, lockouts = 0;
		bool direct = false;
		for (u32 i = 0; i < span.count; ++i)
		{
			const auto& window = span.windows[i];
			direct |= !window.breaks && !window.lockout && window.buttons;
			if (frame < window.first || frame > window.last)
				continue;
			if (window.sequence)
				result.history = true;
			else if (window.lockout)
				lockouts |= window.buttons;
			else if (!window.breaks || !frozen)
			{
				choices |= window.buttons;
				result.last = std::max(result.last, window.last);
				result.latch |= window.breaks;
			}
		}
		// A failed command can be part of a later mash. Leave its history intact
		// even when the delayed copy arrives in the gap after the command.
		if (direct && !result.latch)
			result.history = true;
		// A wrong punch also spends the choice. Kicks only enter the choice for holds that
		// ask for them. A lockout command by itself cannot extend the escape window.
		if (choices)
			result.buttons = word_buttons(static_cast<u8>(3 | choices | (choices & 12 ? lockouts : 0)));
		return result;
	}

	void apply_break_press(step_plan& plan, const port_record& record, const press_window& window, word_ahead next) noexcept
	{
		const u32 tick = plan.escape.base;
		const bool previous_live = record.previous_gate_open && !record.previous_blanked;
		const u16 active = plan.use.mask;
		const u16 down = next.held & active;
		const u16 pressed = previous_live ? next.pressed : down;
		const bool fires = pressed && !plan.use.no_fresh;
		if (fires && !window.latch)
			plan.escape.decided_until = window.last;

		// The punch reaction also accepts 1,1,2 from history. At the scan only its latch may
		// see the first punch early. A delayed 2 can still complete the sequence on its own tick.
		if (window.history && window.latch)
			plan.scan_latch = fires ? static_cast<u8>((down & pad_bits::square ? 1 : 0) | (down & pad_bits::triangle ? 2 : 0)) : u8{0};

		u16 slot = plan.stock;
		u32 previous = plan.previous_loaded;
		for (u32 button = 0; button < button_bits.size(); ++button)
		{
			const u16 bit = button_bits[button];
			const u8 flag = static_cast<u8>(1u << button);
			const bool stock = plan.stock & bit;
			const bool rise = stock && !(record.previous_stock & bit);
			used_presses pending(record.escape, button);
			if (next.pressed & bit)
			{
				pending.add(record.previous_step + plan.ahead + 1, tick + plan.ahead);
				plan.early |= bit;
			}
			else if (fires && (down & bit) && !stock)
			{
				// A pre-window hold can complete a chord. Its delayed rise is already spent.
				pending.add(tick + 1, tick + plan.ahead);
				plan.early |= bit;
			}

			const bool copy = rise && pending.copy_arrives(tick);
			plan.escape.early[button] = pending.pending(tick);
			const bool used = copy || (stock && !rise && (record.escape.used_held & flag));
			if (copy && (!window.history || plan.held_move != record.held_move))
				plan.masked |= bit;
			if (used)
				plan.escape.used_held |= flag;
			if (window.history)
			{
				if (!window.latch && (window.buttons & bit))
				{
					plan.scan_buttons.mask |= static_cast<u8>(flag * 0x11);
					if (down & bit)
						plan.scan_buttons.value |= static_cast<u8>(flag << 4);
					if (fires && (pressed & bit))
						plan.scan_buttons.value |= flag;
				}
				if (used && plan.held_move != record.held_move)
					slot = static_cast<u16>(slot & ~bit);
				continue;
			}

			if (window.buttons & bit)
			{
				// An edge arriving only in the delayed word was too early for this latch.
				if (rise && !copy)
				{
					plan.missed |= bit;
					plan.escape.used_held |= flag;
				}
				if (down & bit)
					slot |= bit;
				else
					slot = static_cast<u16>(slot & ~bit);
				if (previous_live && !plan.use.no_fresh)
				{
					previous &= ~u32{bit};
					if ((down & bit) && !(pressed & bit))
						previous |= bit;
				}
			}
			else if (used)
			{
				// Held-but-not-fresh would still combine with a new attack after release.
				slot = static_cast<u16>(slot & ~bit);
			}
			else if ((record.escape.restore & bit) && stock && previous_live && !plan.use.no_fresh)
			{
				previous = (previous & ~u32{bit}) | (record.previous_stock & bit);
			}
		}
		plan.escape.restore = static_cast<u16>((slot ^ plan.stock) & window.buttons);
		if (slot != plan.stock)
			plan.slot = slot;
		if (previous != plan.previous_loaded)
		{
			plan.previous_loaded = previous;
			plan.previous_held = previous;
		}
	}

	// Recordings made with version 2 use the original word, history and direction rules together.
	void recording_v2::apply_recorded_word(step_plan& plan, const port_record& record, const actor_view& fighter, const escape_view& view,
		word_ahead next) noexcept
	{
		const u32 tick = plan.escape.base, ahead = plan.ahead, current = plan.previous_loaded;
		const auto& use = plan.use;
		const escape_state& before = record.escape;
		const u16 stock = plan.stock & escape_buttons;
		const u16 stock_rise = static_cast<u16>(stock & ~record.previous_stock);
		escape_state& after = plan.escape;
		u16 held = static_cast<u16>(plan.stock & ~escape_buttons), fired = 0, touched = 0;
		for (u32 button = 0; button < 4; ++button)
		{
			const u16 bit = button_bits[button];
			const u8 flag = static_cast<u8>(1u << button);
			const bool rose = stock_rise & bit;
			const bool window_reads = view.buttons & bit, ahead_press = next.pressed & bit;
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
			bool down = window_reads ? ((next.held & bit) || stock_press) : (stock & bit) != 0;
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
				if ((view.timed & bit) && (next.held & bit) && !(stock & bit) && after.early[button] == std::array<u8, 4>{})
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
			const u16 ahead_way = fighter.gate_open ? static_cast<u16>(next.held & direction_bits) : u16{0};
			const u16 previous_way = previous_live ? static_cast<u16>(use.previous_word & direction_bits) : u16{0};
			const u32 previous = use.no_fresh ? no_fresh_mark : previous_way;
			const u16 pressed = static_cast<u16>(ahead_way & ~previous);
			plan.view = direction_fields(ahead_way, pressed, previous, static_cast<u16>(1u << numpad(previous_way, fighter.facing)), fighter.facing);
		}
	}
} // namespace pbd::throw_break
