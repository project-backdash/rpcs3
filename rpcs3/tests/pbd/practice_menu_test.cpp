#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_game_overlay_model.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/practice/pbd_movement_presets.h"
#include "Emu/PBD/core/practice/pbd_practice_menu.h"
#include "Emu/PBD/core/practice/pbd_practice_mouse.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/practice/pbd_practice_takes.h"
#include "Emu/PBD/core/practice/pbd_practice_wakeup.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

using pbd::test::check;

PBD_TEST(PbdPracticeMenu, EachPageListsItsRowsInOrder)
{
	using namespace pbd::practice;
	// Every settings category ends with Restore Defaults. Practice Settings starts with Training Mode, then the mode's rows.
	check(practice_rows::mode == 0 && practice_rows::first == 1 && practice_rows::wakeup == practice_rows::first + practice_rows::game_options &&
			  practice_rows::throw_escape == practice_rows::wakeup + 1 && practice_rows::movement == practice_rows::throw_escape + 1 &&
			  practice_rows::wavedash_speed == practice_rows::movement + 1 && practice_rows::after_contact == practice_rows::wavedash_speed + 1 &&
			  practice_rows::counted == practice_rows::after_contact + 1 && practice_rows::times == practice_rows::counted + 1 &&
			  practice_rows::input_delay == practice_rows::times + 1 && practice_rows::restore == practice_rows::input_delay + 1 &&
			  practice_rows::count == practice_rows::restore + 1,
		"Offense lists Training Mode, the game's five options, Wake-up, Throw Escape, Movement, Wavedash Speed, Action After a Hit or Block, Count, After, "
		"Input Delay Frames, then Restore Defaults");
	check(static_cast<std::uint32_t>(contact_counted::blocks) == 0 && static_cast<std::uint32_t>(contact_counted::hits) == 1 &&
			  static_cast<std::uint32_t>(contact_counted::either) == 2 && contact_counted_count == 3,
		"Count lists Blocks, Hits, Hits or Blocks");
	check(min_reaction_times == 1 && max_reaction_times == 5, "After lists 1 to 5 times");
	check(pbd::practice::restart_rows::restart == 0 && pbd::practice::restart_rows::position == 1 &&
			  pbd::practice::restart_rows::remember == 2 && pbd::practice::restart_rows::restore == 5 && pbd::practice::restart_rows::count == 6,
		"Restart Settings lists Restart, Restart Position, Remember Position, the two restart choices and Restore Defaults");
	check(restart_rows::restore == restart_rows::switch_positions + 1 && restart_rows::count == restart_rows::restore + 1,
		"Restart Settings ends with Restore Defaults");
	check(dummy_rows::wavedash_speed == dummy_rows::movement + 1 && dummy_rows::movement_end == dummy_rows::wavedash_speed + 1 &&
			  dummy_rows::save_recordings == dummy_rows::trim + 1 && dummy_rows::load_recordings == dummy_rows::save_recordings + 1 &&
			  dummy_rows::input_delay == dummy_rows::load_recordings + 1 && dummy_rows::count == dummy_rows::input_delay + 2,
		"Defense ends with Save and Load Recordings, Input Delay Frames, Restore Defaults; Wavedash Speed and End under the movement");
	check(display_rows::training_overlay == 0 && display_rows::p1_history == 1 && display_rows::p2_history == 2 && display_rows::attack_info == 3 &&
			  display_rows::frame_data == 4 && display_rows::control_hints == 5 && display_rows::movement_streaks == 6 && display_rows::restore == 7 &&
			  display_rows::count == 8,
		"Display Settings lists Training Overlay, P1 and P2 Command History, Attack Info, Frame Data, Control Hints, Movement Streaks, Restore Defaults");
	check(static_cast<std::uint32_t>(training_mode::offense) == 0 && static_cast<std::uint32_t>(training_mode::defense) == 1,
		"Training Mode lists Offense, Defense");
}

PBD_TEST(PbdPracticeMenu, EachTrainingModeShowsItsOwnRows)
{
	using namespace pbd::practice;
	// Each mode's rows follow Training Mode.
	check(practice_row_count(training_mode::offense) == 15 && practice_row_count(training_mode::defense) == 18,
		"Offense has 15 rows including Wake-up and Throw Escape, Defense 18");
	check(!game_option_row(training_mode::offense, practice_rows::counted) && !game_option_row(training_mode::offense, practice_rows::times),
		"Count and After are not game options");
	check(!game_option_row(training_mode::offense, practice_rows::mode) && game_option_row(training_mode::offense, 1) == 0u &&
			  game_option_row(training_mode::offense, 5) == 4u && !game_option_row(training_mode::offense, practice_rows::throw_escape) &&
			  !game_option_row(training_mode::offense, practice_rows::movement) &&
			  !game_option_row(training_mode::offense, practice_rows::after_contact) && !game_option_row(training_mode::offense, practice_rows::restore) &&
			  !game_option_row(training_mode::defense, 1),
		"Offense rows 1..5 are the game's options, and only in Offense");
	check(!defense_row(training_mode::defense, practice_rows::mode) && defense_row(training_mode::defense, 1) == 0u &&
			  defense_row(training_mode::defense, 8) == 7u && defense_row(training_mode::defense, 9) == dummy_rows::interval &&
			  defense_row(training_mode::defense, 11) == dummy_rows::wavedash_speed && defense_row(training_mode::defense, 12) == dummy_rows::movement_end &&
			  defense_row(training_mode::defense, 14) == dummy_rows::save_recordings &&
			  defense_row(training_mode::defense, 15) == dummy_rows::load_recordings && defense_row(training_mode::defense, 16) == dummy_rows::input_delay &&
			  defense_row(training_mode::defense, 17) == dummy_rows::restore && !defense_row(training_mode::defense, 18) &&
			  !defense_row(training_mode::offense, 1) && !defense_row(training_mode::defense, ~0u),
		"Defense rows follow Training Mode, and only in Defense");
}

PBD_TEST(PbdPracticeMenu, APageScrollsWithItsSelectedRow)
{
	using namespace pbd::practice;
	for (const auto count : {practice_row_count(training_mode::offense), practice_row_count(training_mode::defense), restart_rows::count,
			 display_rows::count})
	{
		for (std::uint32_t selected = 0; selected < count; ++selected)
		{
			const auto visible = visible_menu_rows(count, selected, pbd::game_overlay::max_rows);
			check(visible.count <= pbd::game_overlay::max_rows && visible.count <= pbd::practice::mouse::layout{}.rows.size(),
				"every visible settings page fits the panel and pointer rows");
			check(visible.first + visible.selected == selected && visible.selected < visible.count,
				"scrolling keeps the selected page row and its pointer index");
		}
	}
	const auto last_defense = visible_menu_rows(practice_row_count(training_mode::defense), 17, 15);
	check(last_defense.first == 3 && last_defense.count == 15 && last_defense.selected == 14,
		"the last Defense row scrolls three rows and remains the last visible pointer row");
	check(visible_menu_rows(0, 0, 15).count == 0 && visible_menu_rows(17, 16, 0).count == 0,
		"an empty page or zero capacity has no rows");
}

PBD_TEST(PbdPracticeMenu, TheRailChangesThePageAndEntersItsList)
{
	using namespace pbd::practice;
	using pbd::pad_bits::up, pbd::pad_bits::down, pbd::pad_bits::left, pbd::pad_bits::right, pbd::pad_bits::cross, pbd::pad_bits::circle, pbd::pad_bits::l1,
		pbd::pad_bits::r1;
	column_focus focus;
	check(focus.rail && focus.page == 0 && focus.row == 0, "the pause menu must open with the category rail focused");
	focus.row = 5;
	check(rail_step(focus, down, 3) == rail_action::moved && focus.page == 1 && focus.row == 0 && focus.rail,
		"Down on the rail must show the next category's list from its first row and keep the rail focused");
	check(rail_step(focus, up, 3) == rail_action::moved && focus.page == 0 && rail_step(focus, up, 3) == rail_action::moved && focus.page == 2,
		"Up on the rail must wrap from the first category to the last");
	check(rail_step(focus, l1, 3) == rail_action::none && rail_step(focus, r1, 3) == rail_action::none && focus.page == 2 && focus.rail,
		"L1/R1 must no longer change category");
	check(rail_step(focus, left, 3) == rail_action::none && focus.rail, "Left on the rail has nowhere to go");
	check(rail_step(focus, right, 3) == rail_action::entered && !focus.rail && focus.page == 2, "Right must move focus into the shown list");
	check(rail_step(focus, down, 3) == rail_action::none && focus.page == 2, "rail steps must not act while the list has focus");
	focus.rail = true;
	check(rail_step(focus, cross, 3) == rail_action::entered && !focus.rail, "Cross on the rail must also move focus into the list");
	focus.rail = true;
	check(rail_step(focus, circle, 3) == rail_action::resume && focus.rail, "Circle on the rail must resume the fight");
}

PBD_TEST(PbdPracticeMenu, EachCategoryIsReachedFromTheRail)
{
	using namespace pbd::practice;
	using pbd::pad_bits::down, pbd::pad_bits::right, pbd::pad_bits::cross, pbd::pad_bits::circle;
	// The categories (the dummy recording setup lives in Practice Settings' Defense mode).
	namespace category = pbd::practice::categories;
	check(category::count == 8 && category::count <= max_pages && category::count <= pbd::practice::mouse::layout{}.pages.size(),
		"every rail category must be drawn and answer the pointer");
	check(category::restart_settings == 1 && category::display_settings == 2, "Display Settings follows Restart Settings");
	check(category::practice_settings == 0 && category::exit_practice == category::count - 1 &&
			  category::move_list > category::display_settings && category::character_selection == category::move_list + 1 &&
			  category::stage_selection == category::character_selection + 1 && category::settings == category::stage_selection + 1,
		"the rail must keep its order, with Settings just before Exit Practice");
	column_focus rail{true, category::display_settings, 0};
	check(rail_step(rail, down, category::count, true) == rail_action::moved && rail.page == category::move_list,
		"Down must reach Move List");
	check(rail_step(rail, right, category::count) == rail_action::entered && !rail.rail && rail.page == category::move_list,
		"Right enters Move List as it enters every other category");
	rail.rail = true;
	check(rail_step(rail, cross, category::count) == rail_action::entered && !rail.rail, "Cross also enters Move List");
	rail.rail = true;
	check(rail_step(rail, circle, category::count) == rail_action::resume, "Circle on Move List must still resume");
	check(rail_step(rail, down, category::count) == rail_action::moved && rail.page == category::character_selection,
		"Down must pass Move List to Character Selection");
	rail.page = category::exit_practice;
	check(rail_step(rail, down, category::count) == rail_action::moved && rail.page == category::practice_settings,
		"Down on Exit Practice must wrap to Practice Settings");
}

PBD_TEST(PbdPracticeMenu, OnlyCircleOrLeftLeavesAList)
{
	using namespace pbd::practice;
	using pbd::pad_bits::up, pbd::pad_bits::down, pbd::pad_bits::left, pbd::pad_bits::right, pbd::pad_bits::cross, pbd::pad_bits::circle, pbd::pad_bits::l1,
		pbd::pad_bits::r1;
	check(list_back(circle) && list_back(left) && !list_back(right) && !list_back(cross) && !list_back(static_cast<std::uint16_t>(up | down)) &&
			  !list_back(static_cast<std::uint16_t>(l1 | r1)),
		"Circle or Left in the list must return focus to the rail, and nothing else may");
}

PBD_TEST(PbdPracticeMenu, AHighlightWrapsAtBothEnds)
{
	using namespace pbd::practice;
	check(wrap_step(0, 4, false) == 3 && wrap_step(3, 4, true) == 0 && wrap_step(1, 4, true) == 2, "menu highlights must wrap at both ends");
	check(wrap_step(7, 4, true) == 0 && wrap_step(5, 0, true) == 0, "a stale highlight or an empty list must stay in range");
}

PBD_TEST(PbdPracticeMenu, AnOpenListStaysInsideThePanel)
{
	using namespace pbd::practice;
	check(dropdown_top(250.f, 0, 2) == 249.f && dropdown_top(250.f, 1, 2) == 219.f, "the option in effect must line up with its row");
	check(dropdown_top(160.f, 5, 6) == 153.f, "a stack that would rise above the list area must be pushed down into it");
	check(dropdown_top(580.f, 0, 2) == 548.f, "a stack that would pass the panel's bottom edge must be pushed up");
	check(dropdown_top(160.f, 0, 11) == 159.f && dropdown_top(400.f, 0, 11) == 278.f, "an eleven-option list must fit inside the panel");
	// The longest list, Wake-up's fifteen choices with Random last, fills the list area (y 153 to 608) and no more; the pad
	// and the pointer reach only the options a list shows.
	check(pbd::practice::wakeup_option_count <= max_options && max_options == 15, "every Wake-up choice fits the option list");
	check(dropdown_top(160.f, 0, 15) == 158.f && dropdown_top(400.f, 14, 15) == 153.f && 153.f + 30.f * static_cast<float>(max_options) <= 608.f,
		"a fifteen-option list must fit inside the panel");
	check(pbd::practice::mouse::layout{}.options.size() >= max_options, "every option a list shows must be a pointer target");
}

PBD_TEST(PbdPracticeMenu, TheControlBarOffersOnlyTheActionsItShows)
{
	using namespace pbd::practice;
	prompt_bar bar;
	bar.add("{cross}", "Confirm", prompt_action::confirm);
	bar.add("{circle}/{start}", "Resume", prompt_action::resume);
	bar.add("{dpad:udr}", "Move");
	check(bar.count == 3 && bar.items[2].action == prompt_action::none, "a group without an action stays plain");
	check(bar.offers(prompt_action::confirm) && bar.offers(prompt_action::resume) && !bar.offers(prompt_action::back) &&
			  !bar.offers(prompt_action::frequency),
		"the bar must report only the actions it shows");
	check(!bar.offers(prompt_action::none), "a plain group must never count as clickable");
	for (int i = 0; i < 10; ++i)
		bar.add("{start}", "Extra", prompt_action::back);
	check(bar.count == max_prompts && bar.offers(prompt_action::back), "groups past the bar's capacity are dropped");
	check((static_cast<std::uint32_t>(prompt_action::frequency) | prompt_second_key) >> 8 == 1 &&
			  ((static_cast<std::uint32_t>(prompt_action::frequency) | prompt_second_key) & 0xff) == static_cast<std::uint32_t>(prompt_action::frequency),
		"the second-key flag must not collide with an action value");
}

PBD_TEST(PbdPracticeMenu, WavedashSpeedListsTwoToEightASecond)
{
	using namespace pbd::practice;
	// Wavedash Speed: 2 to 8 crouch dashes a second, slowest first, 3 the default.
	check(wavedash_speed_option(2) == 0 && wavedash_speed_option(8) == 6 && wavedash_speed_option(1) == 0 && wavedash_speed_option(99) == 6 &&
			  wavedash_speed_from_option(0) == 2u && wavedash_speed_from_option(6) == 8u &&
			  pbd::practice::movement::default_wavedash_speed == 3,
		"Wavedash Speed lists 2 to 8 a second");
	for (std::uint32_t option = 0; option <= wavedash_speed_option(8); ++option)
		check(wavedash_speed_option(wavedash_speed_from_option(option)) == option, "every Wavedash Speed option reads back as itself");
}

PBD_TEST(PbdPracticeMenu, EachReactionOptionReadsBackAsItself)
{
	using namespace pbd::practice;
	// New reactions follow Fuzzy Duck so saved input numbers keep their meaning.
	using pbd::practice::movement::reaction_input;
	check(static_cast<std::uint32_t>(after_contact::none) == 0 && static_cast<std::uint32_t>(after_contact::movement) == 1 &&
			  static_cast<std::uint32_t>(after_contact::action) == 2 && static_cast<std::uint32_t>(after_contact::moves) == 3 &&
			  after_contact_kinds == 4 && reaction_first_input == 1 &&
			  reaction_moves_option == 10 && reaction_recording_option == 11 && after_contact_options == 12 && after_contact_options <= max_options,
		"Action After a Hit or Block lists None, nine inputs, Select from Move List and Recording");
	constexpr std::size_t input_count = 9;
	check(pbd::practice::movement::reaction_input_count == input_count, "nine reactions");
	for (std::uint32_t i = 0; i < input_count; ++i)
	{
		const auto reaction = reaction_from_option(reaction_first_input + i);
		check(reaction && reaction->kind == after_contact::movement && static_cast<std::uint32_t>(reaction->input) == i,
			"each input option is that input");
		check(reaction_option(*reaction) == reaction_first_input + i, "and reads back as itself");
	}
	check(reaction_from_option(0) == contact_reaction{} && reaction_option(contact_reaction{}) == 0, "None is the first option");
	check(reaction_from_option(reaction_moves_option)->kind == after_contact::moves && reaction_option({after_contact::moves}) == reaction_moves_option,
		"Select from Move List");
	check(reaction_from_option(reaction_recording_option)->kind == after_contact::action &&
			  reaction_option({after_contact::action, 6}) == reaction_recording_option,
		"every recorded Dummy Action is under Recording");
	check(!reaction_from_option(after_contact_options) && !reaction_from_option(~0u), "nothing past Recording");
	check(reaction_option({after_contact::none, 5, reaction_input::crouch}) == 0, "the slot and input only matter for their kinds");
}

PBD_TEST(PbdPracticeMenu, OnlyTheDashLoopsHaveADashEnd)
{
	using namespace pbd::practice;
	// The end row is Wavedash End for a wavedash, Dash End for the two dash loops, and dimmed for anything else.
	using pbd::practice::movement::preset;
	check(end_row_for(preset::wavedash) == end_row::wavedash && end_row_for(preset::forward_dash) == end_row::dash &&
			  end_row_for(preset::backdash_cancel) == end_row::dash && end_row_for(preset::backdash) == end_row::none &&
			  end_row_for(preset::none) == end_row::none && end_row_for(preset::jump_back) == end_row::none,
		"Dash End belongs to Continuous Forward Dash and Continuous Backdash only");
}

PBD_TEST(PbdPracticeMenu, TheOverlayRowOffersDisplayAndHide)
{
	using namespace pbd::practice;
	const snapshot fresh{};
	// The row's two choices: Display (the default) first, then Hide.
	const auto overlay = menu::display_choices(display_rows::training_overlay, fresh.displays);
	check(overlay.options.size() == 2 && overlay.options[0].text == "Display" && overlay.options[0].is_default &&
			  overlay.options[1].text == "Hide" && !overlay.options[1].is_default && overlay.current == 0,
		"Training Overlay offers Display, the default, and Hide");
	auto hidden = fresh.displays;
	hidden.training_overlay = false;
	check(menu::display_choices(display_rows::training_overlay, fresh.displays).current == 0 &&
			  menu::display_choices(display_rows::training_overlay, hidden).current == 1,
		"the row shows the overlay's state");
	// With the game's Game Input Display off, Hide's help says where to turn it on; otherwise the plain help stays.
	const auto guided = menu::display_choices(display_rows::training_overlay, fresh.displays, true);
	check(guided.options[1].help.find("turn on Game Input Display in Offense") != std::string::npos &&
			  overlay.options[1].help.find("Game Input Display") == std::string::npos && guided.options[0].help == overlay.options[0].help,
		"Hide names Game Input Display only while the game's input display is off");
	check(menu::display_choices(display_rows::p1_history, fresh.displays).options.size() == 2 &&
			  menu::display_choices(display_rows::restore, fresh.displays).options.empty(),
		"the rows below keep their own choices and Restore Defaults has none");
}

PBD_TEST(PbdPracticeMenu, ACharacterSelectionStopsAPlaybackAndRefusesATake)
{
	using namespace pbd::practice;
	// Character and Stage Selection: one press from an idle dummy or during playback (Defense's actions or Offense's
	// Movement, which stop first); a take being recorded or waited for refuses.
	check(selection_gate_for(dummy_state::idle) == selection_gate::go, "an idle dummy goes to the selection at once");
	check(selection_gate_for(dummy_state::playing) == selection_gate::stop_then_go, "playback stops, then the selection runs");
	check(selection_gate_for(dummy_state::recording) == selection_gate::refuse &&
			  selection_gate_for(dummy_state::ready) == selection_gate::refuse &&
			  selection_gate_for(dummy_state::confirm) == selection_gate::refuse,
		"a take in progress, or one not yet kept, refuses the selection");
	// Only Defense's playback is named: Offense's Movement and reaction stop silently and start again on their
	// own in the new fight. Nothing is named when nothing stops.
	for (const auto phase : {dummy_state::idle, dummy_state::recording, dummy_state::playing, dummy_state::ready})
	{
		const auto gate = selection_gate_for(phase);
		check(selection_names_stop(training_mode::offense, gate) == false, "Offense's Movement stops for a selection without a word");
		check(selection_names_stop(training_mode::defense, gate) == (phase == dummy_state::playing),
			"Defense names the stop exactly when its playback is the one stopping");
	}
}

PBD_TEST(PbdPracticeMenu, TheGamesOptionsSurviveTheirPackedWord)
{
	using namespace pbd::practice;
	// The game's five options travel packed in one word; every value the menu can hold survives the round trip.
	std::uint32_t combinations = 0;
	for (std::uint32_t action = 0; action <= 10; ++action)
		for (std::uint32_t counter = 0; counter <= 1; ++counter)
			for (std::uint32_t capture = 0; capture <= 1; ++capture)
				for (std::uint32_t attack = 0; attack <= 2; ++attack)
					for (std::uint32_t analysis = 0; analysis <= 1; ++analysis)
					{
						const std::array<std::uint32_t, game_option_count> values{action, counter, capture, attack, analysis};
						const auto packed = pack_game_options(values);
						check(unpack_game_options(packed) == values && packed < (1u << 12), "packed game options must round-trip");
						++combinations;
					}
	check(combinations == 11 * 2 * 2 * 3 * 2, "every combination of the game's options was packed");
	check(pack_game_options({10, 1, 1, 2, 1}) == (10u | 1u << 4 | 1u << 6 | 2u << 8 | 1u << 10), "the packed layout must stay fixed");
}

PBD_TEST(PbdPracticeMenu, SelectAndCircleRunsTheDummysAction)
{
	using namespace pbd::practice;
	// SELECT+Circle in the fight: ready starts the take and a recording ends it; Defense toggles playback; Offense with a
	// Movement turns the movement off and on.
	check(select_circle(training_mode::defense, dummy_state::ready) == circle_chord::start_recording &&
			  select_circle(training_mode::offense, dummy_state::ready) == circle_chord::start_recording,
		"ready to record: SELECT+Circle starts the take");
	check(select_circle(training_mode::defense, dummy_state::idle) == circle_chord::start_playback &&
			  select_circle(training_mode::defense, dummy_state::playing) == circle_chord::stop_playback,
		"in Defense SELECT+Circle starts playback and, pressed again, stops it");
	check(select_circle(training_mode::offense, dummy_state::idle) == circle_chord::needs_defense,
		"outside Defense SELECT+Circle never starts playback or a recording");
	check(select_circle(training_mode::offense, dummy_state::playing) == circle_chord::stop_playback, "playback can always be stopped");
	check(select_circle(training_mode::defense, dummy_state::recording) == circle_chord::stop_recording,
		"SELECT+Circle stops a take in progress, as START does");
	check(select_circle(training_mode::offense, dummy_state::idle, true) == circle_chord::toggle_movement &&
			  select_circle(training_mode::offense, dummy_state::playing, true) == circle_chord::toggle_movement,
		"in Offense with a Movement SELECT+Circle turns the movement off or on, moving or not");
	check(select_circle(training_mode::defense, dummy_state::idle, true) == circle_chord::start_playback &&
			  select_circle(training_mode::defense, dummy_state::playing, true) == circle_chord::stop_playback,
		"Defense keeps its playback toggle whatever movement is chosen");
	check(select_circle(training_mode::offense, dummy_state::recording, true) == circle_chord::stop_recording &&
			  select_circle(training_mode::offense, dummy_state::ready, true) == circle_chord::start_recording,
		"a take is started and stopped the same way in either mode");
}

PBD_TEST(PbdPracticeMenu, AFrequencyStepsByOneFromZeroToTen)
{
	using namespace pbd::practice;
	check(step_frequency(1, false) == 0 && step_frequency(1, true) == 2 && step_frequency(10, true) == 10 && step_frequency(10, false) == 9,
		"frequency must step by one inside 0..10");
	check(step_frequency(0, false) == 0 && step_frequency(0, true) == 1 && min_frequency == 0,
		"Frequency 0 is the bottom: the action stays recorded and is never chosen");
	check(step_frequency(42, false) == 9 && step_frequency(42, true) == 10, "an out-of-range weight must be clamped before stepping");
}

PBD_TEST(PbdPracticeMenu, PlaybackNeedsAnActionAboveFrequencyZero)
{
	using namespace pbd::practice;
	// Every recorded action at 0 is reported; an empty slot's 0 means nothing, and one action above 0 is enough to play.
	const std::array<bool, 8> two{true, false, true, false, false, false, false, false}, none{};
	check(every_action_at_zero(two, {0, 7, 0, 0, 0, 0, 0, 0}) && !every_action_at_zero(two, {0, 0, 3, 0, 0, 0, 0, 0}) &&
			  !every_action_at_zero(none, {}),
		"playback says so only when actions are recorded and all are at Frequency 0");
	// The weighted pick never chooses a slot at 0: the percentages give it nothing, and the others share 100.
	const auto shares = pbd::practice::controls::percentages({0, 0, 3, 0, 0, 0, 1, 0});
	check(shares[0] == 0 && shares[2] == 75 && shares[6] == 25, "a Frequency 0 action has no share");
	check(!pbd::practice::controls::playback_available({0, 0, 0, 0, 0, 0, 0, 0}) &&
			  pbd::practice::controls::playback_available({0, 0, 1, 0, 0, 0, 0, 0}),
		"with every weight 0 nothing is available to play");
}

PBD_TEST(PbdPracticeMenu, TheMovementListOffersTheFiveTechniques)
{
	namespace movement = pbd::practice::movement;
	using movement::preset;
	// Offense's Movement Technique lists the techniques only, each option its preset.
	const auto list = pbd::practice::menu::technique_choices(preset::backdash, std::nullopt);
	const std::array<std::string_view, 5> names{"Neutral", "Wavedash", "Continuous Backdash", "Continuous Forward Dash", "Backdash"};
	check(list.options.size() == names.size() && movement::technique_count == names.size(), "five techniques");
	for (std::size_t i = 0; i < names.size(); ++i)
		check(list.options[i].text == names[i] && movement::preset_name(static_cast<preset>(i)) == names[i], "techniques in preset order");
	check(
		list.options[0].is_default && list.current == static_cast<std::uint32_t>(preset::backdash), "Neutral is the default and the option in effect is shown");
	for (const auto plain : {preset::sidestep_left, preset::sidestep_right, preset::sidewalk_left, preset::sidewalk_right, preset::crouch, preset::jump_back})
	{
		check(!movement::is_technique(plain), "a plain input is not a technique");
		check(pbd::practice::menu::technique_choices(plain, std::nullopt).current == 0, "a plain input saved before shows as Neutral");
	}
	check(!pbd::practice::menu::technique_choices(preset::none, 0x10u).options[1].enabled &&
			  pbd::practice::menu::technique_choices(preset::none, 0x24u).options[1].enabled,
		"Wavedash is for the three wavedash fighters only");
}

PBD_TEST(PbdPracticeMenu, ALongMoveNameIsCutBetweenCharacters)
{
	for (std::size_t limit = 0; limit < 4; ++limit)
		check(pbd::practice::menu::shortened("long", limit) == std::string(limit, '.'));
	check(pbd::practice::menu::shortened("The longest combo name in the list", 26) == "The longest combo name..." &&
			  pbd::practice::menu::shortened("Jab", 26) == "Jab" && pbd::practice::menu::shortened("ab\xC3\xA9\xC3\xA9\xC3\xA9", 7) == "ab\xC3\xA9...",
		"a long move name is cut between characters and marked");
}
