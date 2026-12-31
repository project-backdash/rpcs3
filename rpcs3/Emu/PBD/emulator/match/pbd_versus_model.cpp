#include "stdafx.h"
#include "Emu/PBD/emulator/match/pbd_versus_model.h"
#include "Emu/PBD/core/match/pbd_stage_names.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"

#include <algorithm>
#include <array>

namespace pbd::versus
{
	void open_setup(setup& s, std::string name, const layout& now, u16 held)
	{
		s = {};
		s.open = true;
		s.name = std::move(name);
		s.current = s.previous = now;
		s.held = held;
	}

	setup_effect step(setup& s, u16 word)
	{
		const u16 pressed = static_cast<u16>(word & ~s.held);
		s.held = word;
		if (!s.open || !pressed)
			return setup_effect::none;
		s.refused = false;
		if (s.checking)
		{
			if (pressed & select)
				s.checking = false;
			return setup_effect::none;
		}
		if (pressed & start)
		{
			s.open = false;
			return setup_effect::closed;
		}
		if (pressed & up)
			s.focus = (s.focus + setup_rows - 1) % setup_rows;
		else if (pressed & down)
			s.focus = (s.focus + 1) % setup_rows;
		if (s.focus < action_rows)
		{
			if (pressed & select)
			{
				if (!removable(s.focus))
					return setup_effect::none;
				return pbd::controllers::settings::unassign(s.current, action_of(s.focus)) ? setup_effect::changed : setup_effect::none;
			}
			using pbd::controllers::settings::assigned;
			const auto& bits = pbd::controllers::settings::slot_bits;
			for (u32 slot = 0; slot < bits.size(); ++slot)
				if (pressed & bits[slot])
				{
					const auto result = pbd::controllers::settings::assign_slot(s.current, action_of(s.focus), slot);
					s.refused = result == assigned::last_attack;
					return result == assigned::changed ? setup_effect::changed : setup_effect::none;
				}
			return setup_effect::none;
		}
		if (pressed & circle)
		{
			s.open = false;
			return setup_effect::closed;
		}
		if (!(pressed & cross))
			return setup_effect::none;
		switch (static_cast<setup_row>(s.focus))
		{
		case setup_row::check: s.checking = true; return setup_effect::none;
		case setup_row::restore_previous:
			if (s.current == s.previous)
				return setup_effect::none;
			s.current = s.previous;
			return setup_effect::changed;
		case setup_row::restore_default:
			if (s.current == default_layout())
				return setup_effect::none;
			s.current = default_layout();
			return setup_effect::changed;
		case setup_row::done: s.open = false; return setup_effect::closed;
		}
		return setup_effect::none;
	}

	u32 attacks_of(const layout& l, u16 word)
	{
		u32 out = 0;
		const auto& bits = pbd::controllers::settings::slot_bits;
		for (u32 slot = 0; slot < bits.size(); ++slot)
			if (word & bits[slot])
				out |= pbd::controllers::settings::limbs(l[slot]);
		return out;
	}

	std::optional<next> step(menu& m, const std::array<u16, sides>& words)
	{
		const u16 pressed = static_cast<u16>(words[m.player] & ~m.held[m.player]);
		m.held = words;
		if (!m.open)
			return {};
		if (pressed & up)
			m.focus = (m.focus + next_count - 1) % next_count;
		else if (pressed & down)
			m.focus = (m.focus + 1) % next_count;
		if (!(pressed & cross))
			return {};
		m.open = false;
		return static_cast<next>(m.focus);
	}

	u32 draw_stage(u32 random, std::optional<u32> avoid)
	{
		constexpr auto& roster = pbd::stage_names::names;
		static_assert(std::count_if(roster.begin(), roster.end(), [](const auto& stage)
						  {
							  return pbd::stage_rule::loadable(stage.first);
						  }) >= 2);
		std::array<u32, roster.size()> stages;
		std::size_t used = 0;
		for (const auto& [id, name] : roster)
			if (pbd::stage_rule::loadable(id) && (!avoid || id != *avoid))
				stages[used++] = id;
		return stages[random % used];
	}
} // namespace pbd::versus
