// Practice's settings pages: finding a row's line, the rows both training modes share, Restart Settings and Display Settings.
#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"

namespace category = pbd::practice::categories;
namespace menu = pbd::practice::menu;
namespace practice_rows = pbd::practice::practice_rows;
namespace restart_rows = pbd::practice::restart_rows;
using pbd::practice::training_mode;

namespace pbd::session_runtime
{
	// The rows of both training modes: Training Mode and Input Delay Frames.
	struct shared_page
	{
		dummy_settings settings;
		pbd::practice::training_mode& training_mode;
		pbd::practice::input_delay& input_delay;
		practice_menu_state& menu;
		const bool& pause_valid;
		const u32 row;

		std::optional<settings_line> find() const;

	private:
		choice_list training_mode_choices();
		void choose_training_mode(u32 option);
		std::string training_mode_waits();
		choice_list input_delay_choices();
		void choose_input_delay(u32 option);
	};
} // namespace pbd::session_runtime

namespace
{
	// Restart Position's choices in menu order; the placement enum also has the round-start value the menu never offers.
	constexpr std::array<pbd::game_lifecycle::placement, 7> placements{
		pbd::game_lifecycle::placement::centre, pbd::game_lifecycle::placement::remembered,
		pbd::game_lifecycle::placement::left_wall, pbd::game_lifecycle::placement::right_wall,
		pbd::game_lifecycle::placement::foreground_wall, pbd::game_lifecycle::placement::background_wall,
		pbd::game_lifecycle::placement::random};
	constexpr const char* training_mode_help =
		"Offense: the game's dummy options and a Movement Technique. Defense: actions you record for the dummy, played with {select}+{circle}.";
} // namespace

// The line of a row of the category in view, or nothing for a row that acts at once and in the categories without settings.
auto pbd::session_runtime::practice_control_steps::row_line(u32 row) -> std::optional<settings_line>
{
	switch (practice.menu.page)
	{
	case category::practice_settings:
		if (auto line = shared_page{settings(), practice.training_mode, practice.input_delay, practice.menu, practice.native.pause_valid, row}.find())
			return line;
		if (practice.training_mode == training_mode::offense)
			return offense_page{settings(), calls(), practice.menu, practice.native.route, row}.find();
		if (cursor().defense_row(row))
			return defense_page{settings(), pause_menu(), store(), row}.find();
		return std::nullopt;
	case category::restart_settings: return restart_settings(row).find();
	case category::display_settings: return display_settings(row).find();
	default: return std::nullopt;
	}
}

auto pbd::session_runtime::practice_control_steps::row_choices(u32 row) -> choice_list
{
	const auto line = row_line(row);
	return line ? line->choices() : choice_list{};
}

// Puts an option the row offered in effect.
void pbd::session_runtime::practice_control_steps::choose_row(u32 row, u32 option)
{
	if (const auto line = row_line(row))
		line->choose(option);
}

auto pbd::session_runtime::shared_page::find() const -> std::optional<settings_line>
{
	if (row == practice_rows::mode)
		return page_line<shared_page>{row, "Training Mode", training_mode_help, &shared_page::training_mode_choices, &shared_page::choose_training_mode,
			&shared_page::training_mode_waits}
		    .bind(*this);
	if (pbd::practice::input_delay_row(training_mode, row))
		return page_line<shared_page>{row, "Input Delay Frames",
			"How many frames late your fighter acts on your buttons, as in an online match with input delay.",
			&shared_page::input_delay_choices, &shared_page::choose_input_delay}
		    .bind(*this);
	return std::nullopt;
}

auto pbd::session_runtime::shared_page::training_mode_choices() -> choice_list
{
	choice_list out;
	menu::append(out, "Offense", "The dummy follows the game's options, such as Dummy Action, or a Movement Technique you choose.", true);
	menu::append(out, "Defense", "The dummy plays your recordings: set them up here, then {select}+{circle} starts and stops playback in the fight.");
	out.current = static_cast<u32>(training_mode);
	return out;
}

// Stop playback before switching the dummy to the chosen mode's movement or stock Dummy Action.
// Defense leaves it idle until SELECT+Circle starts playback.
void pbd::session_runtime::shared_page::choose_training_mode(u32 option)
{
	const auto mode = static_cast<pbd::practice::training_mode>(option);
	if (mode == training_mode)
		return;
	const bool was_playing = settings.dummy.state == dummy_state::playing;
	if (was_playing)
		settings.dummy.stop_playback(settings.index, "training_mode", settings.chosen);
	training_mode = mode;
	settings.offense_off = false;
	settings.options.movement_refresh();
	// Changing modes changes row meanings; invalidate queued pointer actions.
	++menu.mouse_revision;
	settings.dummy.log(practice_row("practice_training_mode", settings.index)
			.integer("mode", static_cast<u32>(mode))
			.boolean("stopped_playback", was_playing)
			.line());
}

// Dimmed, the row keeps its help.
std::string pbd::session_runtime::shared_page::training_mode_waits()
{
	return pause_valid ? std::string() : std::string(training_mode_help);
}

auto pbd::session_runtime::shared_page::input_delay_choices() -> choice_list
{
	return menu::input_delay_choices(settings.input_delay_frames);
}

// A new delay starts its line empty, so the fight's next words wait the new number of frames.
void pbd::session_runtime::shared_page::choose_input_delay(u32 option)
{
	settings.input_delay_frames = option;
	input_delay.clear();
	settings.dummy.log(practice_row("practice_input_delay", settings.index)
			.integer("frames", option)
			.line());
}

auto pbd::session_runtime::wavedash_speed_choices(u32 current) -> choice_list
{
	namespace movement = pbd::practice::movement;
	choice_list out;
	for (u32 speed = movement::min_wavedash_speed; speed <= movement::max_wavedash_speed; ++speed)
		menu::append(out, pbd::practice::wavedash_speed_text(speed), pbd::practice::wavedash_speed_help(speed), speed == movement::default_wavedash_speed);
	out.current = pbd::practice::wavedash_speed_option(current);
	return out;
}

std::string pbd::session_runtime::move_count_text(std::size_t count)
{
	return count == 1 ? std::string("1 move") : fmt::format("%u moves", static_cast<u32>(count));
}

auto pbd::session_runtime::restart_page::find() const -> std::optional<settings_line>
{
	static constexpr page_line<restart_page> rows[]{
		{restart_rows::position, "Restart Position", "Where Restart puts both fighters.",
			&restart_page::position_choices, &restart_page::choose_position},
		{restart_rows::dummy_direction, "Dummy Direction", "Which way the dummy faces on Restart, except at a remembered position.",
			&restart_page::direction_choices, &restart_page::choose_direction},
		{restart_rows::switch_positions, "Switch Positions", "Whether you and the dummy trade places on Restart, except at a remembered position.",
			&restart_page::switch_choices, &restart_page::choose_switch},
	};
	return find_line(*this, rows);
}

void pbd::session_runtime::restart_page::restore_defaults()
{
	restart.position = pbd::game_lifecycle::placement::centre;
	restart.variant = {};
}

auto pbd::session_runtime::restart_page::position_choices() -> choice_list
{
	std::array<bool, placements.size()> available{};
	const auto lifetime = fight_scope(matches, match_start);
	u32 current = 0;
	for (u32 i = 0; i < placements.size(); ++i)
	{
		available[i] = pbd::game_lifecycle::placement_available(placements[i], lifetime, restart.placement);
		if (placements[i] == restart.position)
			current = i;
	}
	return menu::restart_choices(current, available);
}

void pbd::session_runtime::restart_page::choose_position(u32 option)
{
	restart.position = placements[option];
}

auto pbd::session_runtime::restart_page::direction_choices() -> choice_list
{
	return menu::direction_choices(restart.variant.dummy_back);
}

void pbd::session_runtime::restart_page::choose_direction(u32 option)
{
	restart.variant.dummy_back = option == 1;
	log_variant();
}

auto pbd::session_runtime::restart_page::switch_choices() -> choice_list
{
	return menu::switch_choices(restart.variant.switched);
}

void pbd::session_runtime::restart_page::choose_switch(u32 option)
{
	restart.variant.switched = option == 1;
	log_variant();
}

void pbd::session_runtime::restart_page::log_variant()
{
	dummy.log(practice_row("practice_restart_variant", index)
			.boolean("switched", restart.variant.switched)
			.boolean("dummy_back", restart.variant.dummy_back)
			.line());
}

auto pbd::session_runtime::display_page::find() const -> std::optional<settings_line>
{
	if (row >= pbd::practice::display_table.size())
		return std::nullopt;
	const auto& display = pbd::practice::display_table[row];
	return page_line<display_page>{row, display.label, display.help, &display_page::choices, &display_page::choose, &display_page::waits}.bind(*this);
}

void pbd::session_runtime::display_page::restore_defaults()
{
	view.displays = {};
	log();
}

auto pbd::session_runtime::display_page::choices() -> choice_list
{
	// Only Training Overlay's help depends on the game's Game Input Display; an unreadable value keeps the plain help.
	bool input_display_off = false;
	if (row == pbd::practice::display_rows::training_overlay)
	{
		const auto native = pbd::practice::native::inspect(true);
		u32 value = umax;
		input_display_off = native.practice &&
		                    read_word(native.practice + game_address::practice_option::input_display, value) &&
		                    value == 0;
	}
	return menu::display_choices(row, view.displays, input_display_off);
}

void pbd::session_runtime::display_page::choose(u32 option)
{
	view.displays.*pbd::practice::display_table[row].setting = option == 0;
	log();
}

// Hide keeps each display's own choice; those rows wait until the overlay shows again.
std::string pbd::session_runtime::display_page::waits()
{
	const bool available = row == pbd::practice::display_rows::training_overlay || view.displays.training_overlay;
	return available ? "" : "Set Training Overlay to Display first.";
}

void pbd::session_runtime::display_page::log()
{
	const auto& displays = view.displays;
	dummy.log(pbd::json::object_writer{}
			.string("type", "practice_display")
			.boolean("overlay", displays.training_overlay)
			.boolean("history", displays.p1_history || displays.p2_history)
			.boolean("history_p1", displays.p1_history)
			.boolean("history_p2", displays.p2_history)
			.boolean("attack_info", displays.attack_info)
			.boolean("frame_data", displays.frame_data)
			.boolean("hints", displays.control_hints)
			.boolean("streaks", displays.movement_streaks)
			.line());
}
