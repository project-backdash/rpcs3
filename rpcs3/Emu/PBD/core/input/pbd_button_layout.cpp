#include "Emu/PBD/core/input/pbd_button_layout.h"

#include <array>

namespace pbd::controllers::settings
{
	namespace
	{
		// The Button Layout's words and its rule for a press, the same as in the launcher's settings, for the game's own two pages
		// of it: Settings > Controls and Versus's Controller Setup.
		constexpr std::array<std::string_view, 4> attack_names{"Left Punch", "Right Punch", "Left Kick", "Right Kick"};
	} // namespace

	bool is_attack(std::string_view assignment) noexcept
	{
		return assignment.size() == 1 && assignment[0] >= '1' && assignment[0] <= '4';
	}

	std::string action_words(std::string_view action)
	{
		return is_attack(action) ? std::string(attack_names[static_cast<unsigned>(action[0] - '1')]) + " (" + std::string(action) + ")" : std::string(action);
	}

	assigned assign_slot(layout& mapping, std::string_view action, std::uint32_t slot)
	{
		if (slot >= mapping.size())
			return assigned::unchanged;
		const std::string previous = mapping[slot];
		if (previous == action)
		{
			bool freed = false;
			for (std::uint32_t i = 0; i < mapping.size(); ++i)
			{
				if (i == slot || mapping[i] != action)
					continue;
				mapping[i] = "off";
				freed = true;
			}
			return freed ? assigned::changed : assigned::unchanged;
		}
		bool held = false, kept = false;
		for (std::uint32_t i = 0; i < mapping.size(); ++i)
		{
			held = held || (i != slot && mapping[i] == action);
			kept = kept || (i != slot && mapping[i] == previous);
		}
		if (!held && !kept && is_attack(previous))
			return assigned::last_attack;
		bool first = true;
		for (std::uint32_t i = 0; i < mapping.size(); ++i)
		{
			if (i == slot || mapping[i] != action)
				continue;
			mapping[i] = first ? previous : "off";
			first = false;
		}
		mapping[slot] = std::string(action);
		return assigned::changed;
	}

	bool unassign(layout& mapping, std::string_view action)
	{
		bool changed = false;
		for (auto& job : mapping)
		{
			if (job != action)
				continue;
			job = "off";
			changed = true;
		}
		return changed;
	}

	std::string slot_tokens(const layout& mapping, std::string_view action, bool words)
	{
		constexpr std::array<std::string_view, std::tuple_size_v<layout>> button_names{"Square", "Triangle", "Cross", "Circle", "L1", "R1", "L2", "R2",
			"L3", "R3"};
		std::string out;
		for (std::uint32_t i = 0; i < mapping.size(); ++i)
		{
			if (mapping[i] != action)
				continue;
			if (!out.empty())
				out += words ? ", " : "/";
			out += words ? std::string(button_names[i]) : "{" + std::string(button_slots[i]) + "}";
		}
		return out;
	}
} // namespace pbd::controllers::settings
