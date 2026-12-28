#include "Emu/PBD/core/practice/pbd_practice_menu.h"

#include "Emu/PBD/core/practice/pbd_movement_observation.h"
#include "Emu/PBD/core/practice/pbd_practice_input_delay.h"
#include "Emu/PBD/core/practice/pbd_practice_display_model.h"
#include "Emu/PBD/core/practice/pbd_movement_sequence.h"

namespace pbd::practice::menu
{
	void append(choice_list& out, std::string text, std::string help, bool is_default, std::string note)
	{
		if (is_default && note.empty())
			note = "Default";
		out.options.push_back({std::move(text), std::move(note), std::move(help), is_default, true});
	}

	std::string shortened(std::string text, std::size_t limit)
	{
		if (text.size() <= limit || limit < 4)
			return text;
		std::size_t cut = limit - 3;
		while (cut && (static_cast<unsigned char>(text[cut]) & 0xc0) == 0x80)
			--cut;
		while (cut && text[cut - 1] == ' ')
			--cut;
		text.resize(cut);
		return text + "...";
	}

	choice_list restart_choices(std::uint32_t current, const std::array<bool, 7>& available)
	{
		constexpr std::array labels{"Centre", "Remembered", "Left Wall", "Right Wall", "Foreground Wall", "Background Wall", "Random"};
		constexpr std::array help{
			"Both fighters start at the centre of the stage ({select}+{cross} in game).",
			"Both fighters start where you last remembered a position ({select}+{r3} in game).",
			"Both fighters start at the left wall ({select}+{dpad:l} in game).",
			"Both fighters start at the right wall ({select}+{dpad:r} in game).",
			"Both fighters start at the foreground wall ({select}+{dpad:d} in game).",
			"Both fighters start at the background wall ({select}+{dpad:u} in game).",
			"Both fighters start at a new spot, sometimes near a wall."};
		choice_list out;
		for (std::size_t i = 0; i < labels.size(); ++i)
		{
			append(out, labels[i], help[i], i == 0);
			out.options.back().enabled = available[i];
		}
		out.current = current < labels.size() ? current : 0;
		return out;
	}

	choice_list direction_choices(bool back)
	{
		choice_list out;
		append(out, "Front", "The dummy faces you when the fight restarts; at a remembered position it faces as it did.", true);
		append(out, "Back", "The dummy starts with its back to you. Its recorded actions and movement turn it around first.");
		out.current = back ? 1 : 0;
		return out;
	}

	choice_list switch_choices(bool switched)
	{
		choice_list out;
		append(out, "Don't Switch Position", "You and the dummy start where the Restart Position puts each of you.", true);
		append(out, "Switch Position", "You start where the dummy would and the dummy where you would, at every Restart Position.");
		out.current = switched ? 1 : 0;
		return out;
	}

	choice_list input_delay_choices(std::uint32_t frames)
	{
		choice_list out;
		append(out, "Not Set", "Your fighter acts on the frame you press.", true);
		for (std::uint32_t delay = 1; delay <= max_input_delay; ++delay)
			append(out, delay == 1 ? std::string("1 Frame") : std::to_string(delay) + " Frames",
				"Your fighter acts " + (delay == 1 ? std::string("1 frame") : std::to_string(delay) + " frames") +
					" after you press, as in an online match with that much input delay.");
		out.current = frames <= max_input_delay ? frames : 0;
		return out;
	}

	// Movement and technique offer Wavedash alike: greyed out for a dummy that cannot do it.
	static void append_wavedash(choice_list& out, std::optional<std::uint32_t> dummy_row)
	{
		namespace movement = pbd::practice::movement;
		const bool able = !dummy_row || movement::wavedash_character(*dummy_row);
		append(out, movement::preset_name(movement::preset::wavedash),
			able ? "The dummy wavedashes toward you at the Wavedash Speed." : "Only Kazuya, Heihachi and Devil Jin can wavedash.",
			false, able ? "" : "Mishima only");
		out.options.back().enabled = able;
	}

	choice_list movement_choices(pbd::practice::movement::preset current,
		std::optional<std::uint32_t> dummy_row, const char* neutral_help)
	{
		namespace movement = pbd::practice::movement;
		choice_list out;
		// Menu order is the preset order.
		append(out, movement::preset_name(movement::preset::none), neutral_help, true);
		append_wavedash(out, dummy_row);
		append(out, movement::preset_name(movement::preset::backdash_cancel),
			"Korean Backdash Cancel: the dummy backdash cancels away from you without stopping.");
		append(out, movement::preset_name(movement::preset::forward_dash), "The dummy dashes toward you again and again without stopping.");
		append(out, movement::preset_name(movement::preset::backdash),
			"The dummy backdashes once, straight before each action; with no action it follows Dummy Action.");
		append(out, movement::preset_name(movement::preset::sidestep_left),
			"The dummy sidesteps to its own left once, straight before each action; with no action it follows Dummy Action.");
		append(out, movement::preset_name(movement::preset::sidestep_right),
			"The dummy sidesteps to its own right once, straight before each action; with no action it follows Dummy Action.");
		append(out, movement::preset_name(movement::preset::sidewalk_left), "The dummy sidesteps to its own left and keeps walking that way.");
		append(out, movement::preset_name(movement::preset::sidewalk_right),
			"The dummy sidesteps to its own right and keeps walking that way.");
		append(out, movement::preset_name(movement::preset::crouch), "The dummy holds down and stays crouched.");
		append(out, movement::preset_name(movement::preset::jump_back), "The dummy jumps back away from you, again each time it lands.");
		out.current = std::min<std::uint32_t>(static_cast<std::uint32_t>(current), movement::preset_count - 1);
		return out;
	}

	choice_list technique_choices(pbd::practice::movement::preset current, std::optional<std::uint32_t> dummy_row)
	{
		namespace movement = pbd::practice::movement;
		choice_list out;
		append(out, movement::preset_name(movement::preset::none), "The dummy follows Dummy Action.", true);
		append_wavedash(out, dummy_row);
		append(out, movement::preset_name(movement::preset::backdash_cancel),
			"Korean Backdash Cancel: the dummy backdash cancels away from you without stopping.");
		append(out, movement::preset_name(movement::preset::forward_dash), "The dummy dashes toward you again and again without stopping.");
		append(out, movement::preset_name(movement::preset::backdash), "The dummy backdashes away from you, again each time it can.");
		out.current = movement::is_technique(current) ? static_cast<std::uint32_t>(current) : 0u;
		return out;
	}

	choice_list display_choices(std::uint32_t row, const display_settings& displays, bool game_input_display_off)
	{
		choice_list out;
		if (row >= display_table.size())
			return out;
		const auto& display = display_table[row];
		append(out, "Display", display.shown, true);
		append(out, "Hide",
			row == display_rows::training_overlay && game_input_display_off ?
				"Hide every display below. To see the game's inputs, turn on Game Input Display in Offense." :
				display.hidden);
		out.current = displays.*display.setting ? 0 : 1;
		return out;
	}
} // namespace pbd::practice::menu
