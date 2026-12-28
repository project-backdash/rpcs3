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

	void carry(port_record& now, const port_record* before, u32 tick) noexcept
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
			const bool changed = before && ((*before)[port].lookahead != now[port].lookahead || (*before)[port].tech_rolls != now[port].tech_rolls);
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
} // namespace pbd::throw_break
