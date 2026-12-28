// Practice Settings with Training Mode on Offense: the game's own practice options, how the dummy gets up and breaks throws, its
// Movement Technique, and its Action After a Hit or Block.
#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_settings.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"

namespace menu = pbd::practice::menu;
namespace practice_rows = pbd::practice::practice_rows;
using pbd::practice::after_contact;
using native_option = pbd::practice::native::option;

// The pad and the pointer reach only the options an open list shows, so a Wake-up choice past them could never be chosen.
static_assert(pbd::practice::wakeup_option_count <= pbd::practice::max_options, "every Wake-up choice fits the option list");
static_assert(pbd::practice::dummy_action_choices.size() <= pbd::practice::max_options, "every Dummy Action fits the option list");

auto pbd::session_runtime::offense_page::find() const -> std::optional<settings_line>
{
	constexpr auto game_option = [](native_option option, const char* label, const char* help) -> page_line<offense_page>
	{
		return {practice_rows::first + static_cast<u32>(option), label, help, &offense_page::game_option_choices, &offense_page::choose_game_option,
			&offense_page::game_option_waits};
	};
	static constexpr page_line<offense_page> rows[]{
		game_option(native_option::action, "Dummy Action", "What the dummy does between your attacks."),
		game_option(native_option::counter, "Counter Hit", "Make the hits you land count as counter hits."),
		game_option(native_option::command_capture, "Game Input Display", "Show the game's input display."),
		game_option(native_option::attack_data, "Game Attack Data", "Show the game's attack data."),
		game_option(native_option::hit_analysis, "Game Hit Analysis", "Show the game's hit analysis."),
		{practice_rows::wakeup, "Wake-up", "How the dummy gets up after a knockdown. Unavailable choices use Stand Up; Random includes Stay Down.",
			&offense_page::wakeup_choices, &offense_page::choose_wakeup},
		{practice_rows::throw_escape, "Throw Escape", "Whether the dummy breaks your throws. Back throws can't be broken.", &offense_page::throw_escape_choices,
			&offense_page::choose_throw_escape},
		{practice_rows::movement, "Movement Technique",
			"The technique the dummy keeps doing on its own instead of Dummy Action; {select}+{circle} turns it off and on in the fight.",
			&offense_page::technique_choices, &offense_page::choose_technique, &offense_page::technique_waits},
		{practice_rows::wavedash_speed, "Wavedash Speed", "How many crouch dashes a second the dummy's wavedash makes.", &offense_page::technique_speed_choices,
			&offense_page::choose_technique_speed, &offense_page::technique_speed_waits},
		{practice_rows::after_contact, "Action After a Hit or Block",
			"What the dummy does once it recovers from the hits or blocks counted below: a movement, moves from its move list, or one of your recorded Dummy "
			"Actions.",
			&offense_page::reaction_choices, &offense_page::choose_reaction},
		{practice_rows::counted, "Count",
			"Which of your attacks count toward the dummy's reaction: blocked ones, ones that hit, or both. Each contact counts separately.",
			&offense_page::counted_choices, &offense_page::choose_counted, &offense_page::count_waits},
		{practice_rows::times, "After",
			"How many counted hits or blocks bring the reaction, once the dummy can act. Each hit of a string counts; the count starts again after each "
			"reaction and on a Restart.",
			&offense_page::times_choices, &offense_page::choose_times, &offense_page::count_waits},
	};
	return find_line(*this, rows);
}

// The game's options as the game holds them; their stock defaults are not established here, so no option claims to be one.
auto pbd::session_runtime::offense_page::game_option_choices() -> choice_list
{
	choice_list out;
	const auto option = static_cast<native_option>(row - practice_rows::first);
	const auto native = pbd::practice::native::inspect(true);
	u32 value = umax;
	if (!native.practice || !read_word(native.practice + game_address::practice_option::committed[row - practice_rows::first], value))
		return out;
	if (option == native_option::action)
	{
		// While recording or playback routes the dummy (route_dummy), show the action that will be restored.
		if (route.controlled && value == route.written[0])
			value = route.action[0];
		if (value > pbd::practice::game_option_maximum[0])
			return out;
		for (const auto& choice : pbd::practice::dummy_action_choices)
			menu::append(out, std::string(choice.name), std::string(choice.help));
		// Guard All's guard choices are Guard All in the game, so the action and the choice together name the option.
		out.current = pbd::practice::dummy_action_option(value, settings.reactions.guard.option).value_or(0);
	}
	else if (option == native_option::attack_data)
	{
		// Attack Data stores 1 or 2; an unset 0 opens on Type 1, which is what choosing it writes.
		if (value > 2)
			return out;
		menu::append(out, "Type 1", {});
		menu::append(out, "Type 2", {});
		out.current = value == 2 ? 1 : 0;
	}
	else
	{
		if (value > 1)
			return out;
		menu::append(out, "Off", {});
		menu::append(out, "On", {});
		out.current = value;
		if (option == native_option::counter)
		{
			// Counter Hit's Random sets the game's option itself before each contact (guard_frame).
			menu::append(out, "Random", "Each of your hits is a counter hit or not, chosen at random.");
			if (settings.reactions.counter_hit.random)
				out.current = 2;
		}
	}
	return out;
}

void pbd::session_runtime::offense_page::choose_game_option(u32 option)
{
	const auto game = static_cast<native_option>(row - practice_rows::first);
	// How each option stores its choice in the game.
	u32 value = option;
	if (game == native_option::action)
	{
		value = pbd::practice::dummy_action_choices[option].action;
		settings.reactions.guard.choose(pbd::practice::dummy_action_choices[option].guard);
	}
	else if (game == native_option::counter)
	{
		const bool random = option == 2;
		settings.reactions.counter_hit.choose(random);
		value = random ? 0 : option;
	}
	else if (game == native_option::attack_data)
		value = option + 1;
	calls.queue_native(pbd::practice::native::operation::option_commit, value, game);
}

// The game's options stay locked while the dummy records or plays, the Offense Movement included (it drives the dummy through
// the game's Controller action meanwhile).
std::string pbd::session_runtime::offense_page::game_option_waits()
{
	if (settings.dummy.state == dummy_state::idle)
		return {};
	if (settings.dummy.state != dummy_state::playing)
		return dummy_busy;
	return settings.dummy.reacting() ? "The dummy is playing its reaction: let it finish, or {select}+{circle} in the fight, first." :
	                                   "The dummy is playing its Movement: set Movement to Neutral, or {select}+{circle} in the fight, first.";
}

auto pbd::session_runtime::offense_page::wakeup_choices() -> choice_list
{
	choice_list out;
	for (const auto option : pbd::practice::wakeup_menu)
		menu::append(out, std::string(pbd::practice::wakeup_names[static_cast<u32>(option)]),
			"How the dummy gets up after a knockdown; unavailable choices use Stand Up.", option == pbd::practice::wakeup_option::stand_up);
	out.current = pbd::practice::wakeup_menu_row(settings.offense.wakeup);
	return out;
}

void pbd::session_runtime::offense_page::choose_wakeup(u32 option)
{
	settings.offense.wakeup = pbd::practice::wakeup_menu[option];
	// A throw escape under way goes on with its own option.
	settings.reactions.stop_wakeup();
}

auto pbd::session_runtime::offense_page::throw_escape_choices() -> choice_list
{
	using pbd::practice::throw_escape_names;
	choice_list out;
	menu::append(out, std::string(throw_escape_names[0]), "The dummy never breaks your throws.", true);
	menu::append(out, std::string(throw_escape_names[1]), "The dummy breaks every throw that can be broken.");
	menu::append(out, std::string(throw_escape_names[2]), "The dummy breaks about half of your throws, chosen at random.");
	out.current = static_cast<u32>(settings.offense.throw_escape);
	return out;
}

void pbd::session_runtime::offense_page::choose_throw_escape(u32 option)
{
	settings.offense.throw_escape = static_cast<pbd::practice::throw_escape_option>(option);
	settings.reactions.throw_escape_control.reset();
}

auto pbd::session_runtime::offense_page::technique_choices() -> choice_list
{
	return menu::technique_choices(settings.offense.movement, dummy_row());
}

void pbd::session_runtime::offense_page::choose_technique(u32 option)
{
	settings.offense.movement = static_cast<pbd::practice::movement::preset>(option);
	settings.options.movement_refresh();
	settings.offense_changed();
}

// With a reaction chosen the technique waits for None.
std::string pbd::session_runtime::offense_page::technique_waits()
{
	return settings.offense.reaction.kind == after_contact::none ?
	           "" :
	           "The dummy follows Dummy Action between its reactions: set Action After a Hit or Block to None to use a Movement Technique.";
}

auto pbd::session_runtime::offense_page::technique_speed_choices() -> choice_list
{
	return wavedash_speed_choices(settings.offense.wavedash_speed);
}

void pbd::session_runtime::offense_page::choose_technique_speed(u32 option)
{
	settings.offense.wavedash_speed = pbd::practice::wavedash_speed_from_option(option);
	settings.options.movement_refresh();
	settings.offense_changed();
}

std::string pbd::session_runtime::offense_page::technique_speed_waits()
{
	const auto reaction = technique_waits();
	const bool wavedash = pbd::practice::movement::is_wavedash(settings.offense.movement);
	return !reaction.empty() || wavedash ? reaction : "Choose Wavedash for Movement Technique first.";
}

// None, the plain movement inputs, Select from Move List, then Recording, which opens the recorded Dummy Actions.
auto pbd::session_runtime::offense_page::reaction_choices() -> choice_list
{
	if (menu.dropdown_open && menu.dropdown_sub && row == menu.row)
		return recorded_reaction_choices();
	using pbd::practice::dummy_move::source;
	using pbd::practice::movement::reaction_input;
	choice_list out;
	menu::append(out, "None", "After a hit or block the dummy carries on as before.", true);
	constexpr std::array<const char*, pbd::practice::movement::reaction_input_count> input_help{
		"After the counted hit or block the dummy backdashes once.",
		"After the counted hit or block the dummy sidesteps to its own left once.",
		"After the counted hit or block the dummy sidesteps to its own right once.",
		"After the counted hit or block the dummy sidewalks to its own left for a second.",
		"After the counted hit or block the dummy sidewalks to its own right for a second.",
		"After the counted hit or block the dummy holds down for one second.",
		"After the counted hit or block the dummy taps down for 8 frames and stands straight back up, a quick duck as a player does it.",
		"After the counted hit or block the dummy stands and guards highs and mids for one second.",
		"After the counted hit or block the dummy crouches and guards lows for one second."};
	for (u32 i = 0; i < pbd::practice::movement::reaction_input_count; ++i)
	{
		const auto input = static_cast<reaction_input>(i);
		const bool held = input == reaction_input::crouch || pbd::practice::movement::reaction_guard_action(input);
		menu::append(out, pbd::practice::movement::reaction_input_name(input), input_help[i], false,
			held ? "1 second" : input == reaction_input::fuzzy_duck ? "8 frames" :
																	  "");
	}

	auto& bank = settings.move_bank.get();
	const auto& reactions = bank.link.reactions;
	const auto& moves = reactions.after_hit.kind == source::moves ? reactions.after_hit : reactions.after_guard;
	const std::size_t chosen = moves.kind == source::moves ? moves.ids.size() : 0;
	const bool picker = pbd::practice::dummy_move::catalog_available(bank);
	menu::append(out, "Select from Move List",
		picker ? "After the counted hit or block the dummy does a move you choose from its move list, at random when you choose several." :
				 "The move list is available once both fighters have loaded.",
		false, chosen ? move_count_text(chosen) : std::string());
	out.options.back().enabled = picker;

	const bool recorded = std::any_of(settings.dummy.slots.begin(), settings.dummy.slots.end(), [this](const auto& slot)
		{
			return slot.playable();
		});
	menu::append(out, "Recording",
		recorded ? "After the counted hit or block the dummy plays one of your saved Dummy Actions once." :
				   "Set up a Dummy Action first: Training Mode Defense, then a Dummy Action's row.",
		false, settings.offense.reaction.kind == after_contact::action ? dummy_slot_name(settings.offense.reaction.slot) : std::string());
	out.options.back().enabled = recorded;
	out.current = pbd::practice::reaction_option(settings.offense.reaction);
	return out;
}

// Recording's own list: the Defense Dummy Action slots. An empty slot is listed, dimmed, with a pointer to where it is recorded.
auto pbd::session_runtime::offense_page::recorded_reaction_choices() -> choice_list
{
	choice_list out;
	std::optional<u32> first;
	for (u32 i = 0; i < pbd::practice::slot_count; ++i)
	{
		const auto& slot = settings.dummy.slots[i];
		const auto name = dummy_slot_name(i);
		if (!slot.playable())
		{
			menu::append(out, name, "Set up this Dummy Action first: Training Mode Defense, then this Dummy Action's row.", false, "Not Set");
			out.options.back().enabled = false;
			continue;
		}
		if (!first)
			first = i;
		if (slot.moves.empty())
			menu::append(out, name, fmt::format("After the counted hit or block the dummy plays your recorded %s once, then goes back to Dummy Action.", name),
				false, fmt::format("%.1f s", slot.play_words().size() / 60.0));
		else
			menu::append(out, name, "After the counted hit or block the dummy does this slot's move once, then goes back to Dummy Action.",
				false, move_count_text(slot.moves.size()));
	}
	out.current = settings.offense.reaction.kind == after_contact::action ? settings.offense.reaction.slot : first.value_or(0);
	return out;
}

void pbd::session_runtime::offense_page::choose_reaction(u32 option)
{
	auto& reaction = settings.offense.reaction;
	if (std::exchange(menu.dropdown_sub, false))
	{
		// Recording's list: the slot.
		reaction.kind = after_contact::action;
		reaction.slot = option;
	}
	else
	{
		// Recording opens its own list (menu_navigation) and never arrives here.
		const auto chosen = pbd::practice::reaction_from_option(option);
		if (!chosen || chosen->kind == after_contact::action)
			return;
		if (chosen->kind == after_contact::moves)
		{
			// The moves come from the in-game move list; the row becomes Moves once some are on.
			move_list_menu{menu.move_list, settings, calls}.open(pbd::practice::move_list_view::offense_target);
			return;
		}
		reaction.kind = chosen->kind;
		reaction.input = chosen->input;
	}
	// The row's choice is what plays: moves set before give way to it, so they no longer act after every contact
	// whatever Count and After say.
	settings.move_bank.get().link.reactions = {};
	settings.options.movement_refresh();
	settings.offense_changed();
}

auto pbd::session_runtime::offense_page::counted_choices() -> choice_list
{
	// Menu order is the contact_counted order.
	using pbd::practice::contact_counted;
	using pbd::practice::counted_name;
	choice_list out;
	menu::append(out, std::string(counted_name(contact_counted::blocks)), "Count only the attacks the dummy blocks.");
	menu::append(out, std::string(counted_name(contact_counted::hits)), "Count only the attacks that hit the dummy.");
	menu::append(out, std::string(counted_name(contact_counted::either)), "Count every attack the dummy blocks or is hit by.", true);
	out.current = static_cast<u32>(settings.offense.counted);
	return out;
}

void pbd::session_runtime::offense_page::choose_counted(u32 option)
{
	settings.offense.counted = static_cast<pbd::practice::contact_counted>(option);
	settings.offense_changed();
}

auto pbd::session_runtime::offense_page::times_choices() -> choice_list
{
	using pbd::practice::min_reaction_times;
	choice_list out;
	for (u32 times = min_reaction_times; times <= pbd::practice::max_reaction_times; ++times)
	{
		if (times == 1)
			menu::append(out, "1 Time", "The dummy reacts once it recovers from a counted hit or block.", times == min_reaction_times);
		else
			menu::append(out, fmt::format("%u Times", times),
				fmt::format("The dummy reacts after %u counted hits or blocks, once it can act. Each hit of a string counts; the count starts again after the "
							"reaction.",
					times),
				times == min_reaction_times);
	}
	out.current = settings.offense.times - min_reaction_times;
	return out;
}

void pbd::session_runtime::offense_page::choose_times(u32 option)
{
	settings.offense.times = pbd::practice::min_reaction_times + option;
	settings.offense_changed();
}

// Count and After say when the reaction comes; with None they do nothing.
std::string pbd::session_runtime::offense_page::count_waits()
{
	return settings.offense.reaction.kind == after_contact::none ? "Choose an Action After a Hit or Block first." : "";
}

// The movement and the reaction take effect when the fight resumes; choosing either turns the movement back on and restarts
// the contact watch.
void pbd::session_runtime::dummy_settings::offense_changed()
{
	offense_off = false;
	if (dummy.state == dummy_state::playing)
		dummy.stop_playback(index, "offense_setting", chosen);
	contact.reset();
	dummy.log(practice_row("dummy_offense_movement", index)
			.boolean("on", true)
			.integer("movement", static_cast<u32>(offense.movement))
			.integer("after_contact", static_cast<u32>(offense.reaction.kind))
			.integer("reaction_slot", offense.reaction.slot + 1)
			.integer("reaction_input", static_cast<u32>(offense.reaction.input))
			.integer("counted", static_cast<u32>(offense.counted))
			.integer("times", offense.times)
			.integer("tape_frames", static_cast<u32>(options.movement.input_sequence.frames.size()))
			.integer("loop_start", options.movement.input_sequence.loop_start)
			.line());
}

void pbd::session_runtime::dummy_settings::restore_offense_defaults()
{
	reactions.guard.choose(pbd::practice::guard_option::game);
	reactions.counter_hit.choose(false);
	offense = {};
	move_bank.get().link.reactions = {};
	contact.reset();
	offense_off = false;
	options.movement_refresh();
	input_delay_frames = 0;
}
