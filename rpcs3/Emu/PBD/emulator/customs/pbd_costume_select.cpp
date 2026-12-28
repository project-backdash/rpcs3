#include "Emu/PBD/emulator/customs/pbd_costume_select.h"

#include "Emu/PBD/core/game/pbd_game_addresses.h"

#include <algorithm>

namespace pbd::costume_select
{
	namespace
	{
		constexpr u16 reserved = pad_bits::face | l1 | r1 | start;

		// Whether the side stands on the characters of a Practice or Versus select, where its confirm buttons name a costume.
		bool picks_a_character(const hidden_selection::observation& seen)
		{
			const bool mode_has_row = seen.mode == supported_game::practice_mode || seen.mode == supported_game::versus_mode;
			const bool select_rests = seen.scene == supported_game::scene::character_select && seen.subscene == supported_game::scene::nothing_pending;
			return seen.verified && mode_has_row && select_rests && seen.grid_mode == game_address::fighter_grid && seen.state == select_timer::state_character;
		}
	} // namespace

	bool confirm_release::holds(u16 raw) noexcept
	{
		if (!m_waiting)
			return false;
		m_waiting = raw != 0;
		return true;
	}

	std::vector<card> cards(const hidden_selection::tables& tables, u32 fighter,
		std::span<const std::optional<custom_look::look>> customs)
	{
		std::vector<card> out;
		if (fighter >= tables.costumes.size())
			return out;
		for (const auto row : tables.costumes[fighter].rows)
			if (const auto plan = hidden_selection::resolve(tables, row))
				out.push_back({custom_look::look{row}, plan->confirm, {}});
		if (out.empty())
			return out;
		for (u32 slot = 0; slot < std::min<std::size_t>(customs.size(), custom_slots); ++slot)
		{
			if (!customs[slot])
				continue;
			const auto normal = custom_look::normalise(*customs[slot]);
			const auto plan = hidden_selection::resolve(tables, customs[slot]->row);
			const auto* entry = normal ? custom_look::catalogue_row(normal->row) : nullptr;
			if (entry && entry->dressable && plan && plan->character == fighter)
				out.push_back({*normal, plan->confirm, slot});
		}
		return out;
	}

	result row::choose()
	{
		const auto picked = m_cards[m_focus];
		m_last[m_fighter] = remembered{picked.look.row, picked.slot};
		m_committed = picked;
		m_open = false;
		m_release = true;
		return {picked.confirm, picked, false};
	}

	result row::step(const hidden_selection::tables& tables, const hidden_selection::observation& seen, u16 raw,
		std::span<const std::optional<custom_look::look>> customs, bool expired)
	{
		const u16 pressed = raw & ~m_held;
		m_held = raw;
		if (!picks_a_character(seen))
		{
			m_open = m_release = false;
			m_cards.clear();
			m_committed.reset();
			m_fighter = ~u32{0};
			return {};
		}
		if (seen.base_character != m_fighter)
			m_committed.reset();
		// A timeout may wait for a confirmation already in flight. Every retry keeps the same highlighted costume.
		if (expired && m_committed)
			return {m_committed->confirm, m_committed, false};
		if (m_release && !expired)
		{
			m_release = raw != 0;
			return {u16{0}, {}, false};
		}
		if (!m_open || seen.base_character != m_fighter)
		{
			m_open = false;
			m_fighter = seen.base_character;
			m_cards = cards(tables, m_fighter, customs);
			m_focus = 0;
		}
		if (m_cards.empty())
			return {static_cast<u16>(raw & ~reserved), {}, false};
		// A shared countdown chooses the highlighted card even if Cross was already held. Closed rows choose Default 01.
		if (expired)
			return choose();
		if (!m_open)
		{
			if (pressed & triangle)
			{
				m_release = true;
				return {u16{0}, {}, true};
			}
			if (pressed & cross)
				return choose();
			if (pressed & square)
			{
				m_committed.reset();
				m_open = true;
				if (const auto& last = m_last[m_fighter])
					for (u32 i = 0; i < m_cards.size(); ++i)
						if (m_cards[i].look.row == last->row && m_cards[i].slot == last->slot)
							m_focus = i;
				return {u16{0}, {}, false};
			}
			return {static_cast<u16>(raw & ~reserved), {}, false};
		}
		if (pressed & circle)
		{
			m_committed.reset();
			m_open = false;
			m_release = true;
		}
		else if (pressed & cross)
			return choose();
		else if (pressed & left)
			m_focus = (m_focus + static_cast<u32>(m_cards.size()) - 1) % static_cast<u32>(m_cards.size());
		else if (pressed & right)
			m_focus = (m_focus + 1) % static_cast<u32>(m_cards.size());
		else if (pressed & l1)
			m_focus = 0;
		else if (pressed & r1)
		{
			for (u32 i = 0; i < m_cards.size(); ++i)
				if (m_cards[i].slot)
				{
					m_focus = i;
					break;
				}
		}
		return {u16{0}, {}, false};
	}
} // namespace pbd::costume_select
