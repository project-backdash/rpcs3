#pragma once

#include "Emu/PBD/core/display/pbd_control_bar.h"
#include "Emu/PBD/core/display/pbd_live_stats.h"
#include "Emu/PBD/core/display/pbd_settings_model.h"
#include "Emu/PBD/core/display/pbd_settings_run.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// What the overlay draws of the in-game Settings menu, with every word of it.
namespace pbd::settings_menu
{
	struct controller;

	// A copy: the overlay never sees the model or the controller.
	struct view_row
	{
		std::string label;
		std::string value;
		timing when = timing::none;
		bool pending = false;
	};

	using pbd::control_bar::prompt;

	struct view
	{
		bool open = false;
		std::uint64_t revision = 0;
		run_kind run = run_kind::replay;
		// The top level is in view (entries, top_focus); the settings rows and the list are not drawn then. has_top: the
		// settings page goes back to it, so Circle and Esc go back rather than close.
		bool top = false;
		bool has_top = false;
		bool controls = false;
		// A Controls page row waits for its button: the focused row says so.
		bool capturing = false;
		std::uint32_t row_count = pbd::settings_menu::row_count;
		bool leaving = false;
		// The top level's rows as shown, in order, and the focused one's position among them.
		std::vector<std::string> entries;
		std::uint32_t top_focus = 0;
		// The first row is Input Delay: its value, and whether the set locks it. An online set's menu opens on this player's
		// side (0 left, 1 right).
		bool delay_row = false, delay_locked = false, online = false;
		std::uint32_t delay_value = 0, side = 0;
		std::array<view_row, controls_count> rows{};
		std::uint32_t focus = 0;
		bool dropdown = false;
		float stack_top = 0.f;
		std::uint32_t option_focus = 0, option_current = 0;
		std::vector<option> options;
		std::string help;
		std::vector<prompt> prompts;
	};
	view make_view(const model& m, const controller& c, run_kind run);

	// The link can change without any input or change to the menu revision.
	struct connection_line
	{
		std::string text;
		std::uint32_t bars = 0;
		bool operator==(const connection_line&) const = default;
	};
	connection_line connection(const view& menu, const live_stats::snapshot& stats);

	// The window publishes a view when something moved; the overlay draws the last one on the render thread.
	void publish(view value);
	view load();

	std::string value_text(const model& m, row r);
	// The help line of a settings row, and of a top-level row.
	std::string_view row_help(row r) noexcept;
	std::string entry_help(entry e, run_kind run, bool recording = false);
	// The top level's side note: what both leaving rows do to the run in view.
	std::string leave_note(run_kind run);
	// A row's tag. A change still waiting says so in full ("Applies next session").
	std::string_view timing_text(timing t, bool pending = false) noexcept;
	// The rows whose changes take effect at `t`, by their labels ("Resolution, Window, VSync").
	std::string rows_applying(timing t);
} // namespace pbd::settings_menu
