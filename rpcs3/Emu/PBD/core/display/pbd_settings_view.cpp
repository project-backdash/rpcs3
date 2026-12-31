#include "Emu/PBD/core/display/pbd_settings_view.h"
#include "Emu/PBD/core/display/pbd_settings_controller.h"
#include "Emu/PBD/core/display/pbd_settings_layout.h"
#include "Emu/PBD/core/input/pbd_button_layout.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"

#include <algorithm>
#include <mutex>
#include <utility>

namespace pbd::settings_menu
{
	using pbd::controllers::settings::action_words, pbd::controllers::settings::is_attack, pbd::controllers::settings::slot_tokens;

	namespace
	{
		constexpr std::array<std::string_view, entry_count> entry_labels{"Input Delay", "Return to Game", "Controls", "Settings", "Start recording",
			"Challenge list", "Return to Launcher", "Exit Game"};

		constexpr std::array<std::string_view, row_count> labels{
			"Volume", "Resolution", "Window", "VSync", "Audio Output", "Display", "Controller / Button assignments", "Close Settings",
			"Combo Counter", "Punish", "Counter Hit"};

		constexpr std::array<std::string_view, row_count> helps{
			"The game's volume. You hear a change at once, and it is kept for your next session.",
			"The size the game is drawn at. Applies when you close Settings; larger sizes need a faster graphics card.",
			"Fullscreen or a window. Applies when you close Settings.",
			"Matches frames to the screen's refresh to stop tearing; it can add a little delay. Applies when you close Settings.",
#ifdef _WIN32
			"Where the game's sound plays. Windows default follows the device Windows uses. A new choice applies next session.",
#else
			"Where the game's sound plays. System default follows the device the system uses. A new choice applies next session.",
#endif
			"The screen the game opens on. A new choice applies next session.",
			"Choose your controller and change button assignments without leaving the game.",
			"Back to the game. Your changes are kept for your next session."};

		// The settings page's last row under the top level: it goes back up, and the video rows apply as they do on a close.
		constexpr std::string_view back_label = "Back";
		constexpr std::string_view back_help = "Back to the menu. Changes to Resolution, Window and VSync apply now; all are kept for your next session.";

		// What leaving the game does to the run in view.
		std::string leave_words(run_kind run)
		{
			switch (run)
			{
			case run_kind::practice: return "End Practice";
			case run_kind::spectating: return "Stop watching";
			case run_kind::offline: return "Quit the game";
			case run_kind::online_set:
			case run_kind::replay: break;
			}
			return "Stop the replay";
		}

		std::string_view entry_label(entry e, bool recording) noexcept
		{
			if (e == entry::record && recording)
				return "Stop recording";
			return entry_labels[std::min(static_cast<std::uint32_t>(e), entry_count - 1)];
		}

		// The line the top level shows while the launcher ends this run for the chosen row.
		std::string_view leaving_help(entry e) noexcept
		{
			return e == entry::quit ? "Closing Project Backdash..." : "Returning to the launcher...";
		}
	} // namespace

	std::string value_text(const model& m, row r)
	{
		if (r == row::volume)
			return std::to_string(m.current.volume) + (m.audio_muted ? " (Muted)" : "");
		if (r == row::close)
			return {};
		const auto list = options(m, r);
		const auto i = chosen_index(m, m.current, r);
		if (i < list.size())
			return list[i].label;
		switch (r)
		{
		case row::resolution: return std::to_string(m.current.resolution) + "%";
		case row::audio_output: return "Device not connected";
		case row::display: return "Unknown";
		default: return {};
		}
	}

	std::string_view row_help(row r) noexcept
	{
		return helps[std::min(static_cast<std::uint32_t>(r), row_count - 1)];
	}

	std::string entry_help(entry e, run_kind run, bool recording)
	{
		const std::string leave = leave_words(run);
		switch (e)
		{
		case entry::delay: return {};
		case entry::controls: return std::string(helps[static_cast<std::uint32_t>(row::controls)]);
		case entry::online_strip: return "Always show the challenge list, fade it after a rest, or hide it, including challenges.";
		case entry::resume: return "Close the menu and carry on.";
		case entry::settings: return run == run_kind::online_set ? "" : "Volume, resolution, window, VSync, audio output and display.";
		case entry::record:
			return recording ? "Stop and save the recording to your Clips folder." : "Record until you stop it, up to 60 minutes. Saved to your Clips folder.";
		case entry::launcher: return leave + " and go back to the launcher's main menu.";
		case entry::quit: return leave + " and close Project Backdash.";
		}
		return {};
	}

	std::string leave_note(run_kind run)
	{
		std::string words = leave_words(run);
		if (words.front() >= 'A' && words.front() <= 'Z')
			words.front() = static_cast<char>(words.front() - 'A' + 'a');
		return "Return to Launcher and Exit Game " + words + ".";
	}

	std::string_view timing_text(timing t, bool pending) noexcept
	{
		switch (t)
		{
		case timing::now: return "Now";
		case timing::on_close: return pending ? "Applies on close" : "On close";
		case timing::next_session: return pending ? "Applies next session" : "Next session";
		case timing::none: break;
		}
		return {};
	}

	std::string rows_applying(timing t)
	{
		std::string out;
		for (std::uint32_t i = 0; i < row_count; ++i)
			if (when(static_cast<row>(i)) == t)
				out += (out.empty() ? "" : ", ") + std::string(labels[i]);
		return out;
	}

	namespace
	{
		// The Controls page: each action's buttons as glyph tokens in the family of the device in use (its keys on the keyboard),
		// no_button where none does it, the waiting row's prompt, and the control bar for the focused row.
		view controls_view(const model& m, const controller& c, view out)
		{
			out.controls = true;
			out.capturing = c.capture.active;
			out.row_count = controls_count;
			out.focus = std::min(c.controls_focus, controls_count - 1);
			out.rows[0] = {"Controller", "Not connected", timing::none, false};
			for (const auto& d : m.controllers)
				if (d.id == m.current.input.device)
					out.rows[0].value = d.label;
			const auto device = pbd::controllers::read_display();
			const bool keyboard = device.family == "keyboard";
			// The 1 / 2 / 3 / 4 icons name the face buttons by their usual attack, which this page changes: the buttons' names stand.
			const bool words = device.family == "numbers";
			for (std::uint32_t i = 1; i < controls_reset; ++i)
			{
				const auto action = pbd::controllers::settings::assignments[i];
				const auto buttons = slot_tokens(m.current.input.mapping, action, words);
				out.rows[i] = {action_words(action), buttons.empty() ? std::string(pbd::controllers::settings::no_button) : buttons, timing::none, false};
			}
			out.rows[controls_reset] = {"Reset to default", "", timing::none, false};
			out.rows[controls_back] = {c.controls_only ? "Return to Game" : "Back", "", timing::none, false};
			const std::string_view action = pbd::controllers::settings::assignments[std::clamp(out.focus, 1u, controls_reset - 1)];
			const std::string named = action_words(action);
			// A row waits only for a controller (start_capture). Start is named as the way out, so a habit's tap of Circle (Back
			// elsewhere) is never the only one known.
			if (c.capture.active)
			{
				out.rows[out.focus].value = "Press a button";
				const std::string none = is_attack(action) ? "" : " ({select} for none)";
				out.help = "Press a button for " + named + none + ". {start} cancels.";
				if (!c.notice.empty())
					out.help = c.notice;
				out.prompts = {{"{start}", "Cancel"}};
				if (!is_attack(action))
					out.prompts.insert(out.prompts.begin(), prompt{"{select}", "None"});
				return out;
			}
			if (out.focus == 0 || out.focus >= controls_back)
				out.help = m.online ? "The game keeps playing. Your fighter stands still." :
				                      "Changes apply now and are kept for your next session. Other devices still take over when touched.";
			else if (out.focus == controls_reset)
				out.help = "Put every action back on its usual button.";
			else
				out.help = keyboard ? std::string(keyboard_notice) : "Press {cross}, then the button you want for " + named + ".";
			if (!c.notice.empty())
				out.help = c.notice;
			std::string confirm = "Change";
			if (out.focus == controls_reset)
				confirm = "Reset";
			else if (out.focus >= controls_back)
				confirm = out.rows[controls_back].label;
			if (out.focus == 0)
				out.prompts = {{"{dpad:lr}", "Change"}, {"{circle}", "Back"}, {"{dpad:ud}", "Move"}};
			else
				out.prompts = {{"{cross}", confirm}, {"{circle}", "Back"}, {"{dpad:ud}", "Move"}};
			return out;
		}

		// The open list of a row's choices.
		void show_list(view& out, const model& m, const controller& c, row r)
		{
			out.options = options(m, r);
			const auto count = static_cast<std::uint32_t>(out.options.size());
			out.dropdown = count != 0;
			out.stack_top = stack_top(m, r, count);
			out.option_focus = count ? std::min(c.option_focus, count - 1) : 0;
			out.option_current = chosen_index(m, m.current, r);
			out.prompts = {{"{cross}", "Choose"}, {"{circle}", "Back"}, {"{dpad:ud}", "Move"}};
		}

		// The control bar of the top level with `e` in focus and no list open.
		std::vector<prompt> top_prompts(entry e)
		{
			const prompt back{"{circle}", "Return to Game"}, move{"{dpad:ud}", "Move"}, change{"{dpad:lr}", "Change"}, choose{"{cross}", "Choose"};
			// Input Delay changes with Left/Right only; Cross does nothing there.
			if (e == entry::delay)
				return {change, back, move};
			if (e == entry::online_strip)
				return {change, choose, back, move};
			return {choose, back, move};
		}

		view top_view(const model& m, const controller& c, view out)
		{
			out.top = true;
			out.leaving = c.leaving;
			out.online = m.online;
			const entry e = c.focused_entry(m);
			const auto rows = shown_entries(m);
			out.delay_row = !rows.empty() && rows.front() == entry::delay;
			out.delay_locked = m.delay.locked;
			out.delay_value = m.delay.value;
			out.side = m.delay.side;
			for (std::uint32_t i = 0; i < rows.size(); ++i)
			{
				out.entries.emplace_back(
					rows[i] == entry::online_strip ? "Challenge list: " + value_text(m, row::online_strip) : std::string(entry_label(rows[i], m.recording)));
				if (rows[i] == e)
					out.top_focus = i;
			}
			if (c.leaving)
				out.help = std::string(leaving_help(e));
			else
			{
				out.help = c.notice.empty() ? entry_help(e, out.run, m.recording) : c.notice;
				out.prompts = top_prompts(e);
			}
			if (e == entry::online_strip && c.dropdown)
				show_list(out, m, c, row::online_strip);
			return out;
		}

		// The settings page.
		view rows_view(const model& m, const controller& c, view out)
		{
			const auto rows = settings_rows(m);
			out.online = m.online;
			out.row_count = static_cast<std::uint32_t>(rows.size());
			out.focus = std::min(c.focus, out.row_count - 1);
			for (std::uint32_t i = 0; i < out.row_count; ++i)
			{
				const auto r = rows[i];
				out.rows[i] = {std::string(labels[static_cast<std::size_t>(r)]), value_text(m, r), indicator_row(r) ? timing::none : when(r), pending(m, r)};
			}
			if (c.has_top)
				out.rows[out.row_count - 1].label = std::string(back_label);
			const row r = c.focused(m);
			if (!m.online)
				out.help = c.has_top && r == row::close ? std::string(back_help) : std::string(row_help(r));
			if (c.dropdown)
			{
				show_list(out, m, c, r);
				return out;
			}
			const char* leave = c.has_top ? "Back" : "Close";
			if (r == row::close)
				out.prompts.push_back({"{cross}", leave});
			else if (r == row::controls)
				out.prompts.push_back({"{cross}", "Open"});
			else if (r != row::volume)
				out.prompts.push_back({"{cross}", "Choose"});
			if (r != row::close && r != row::controls)
				out.prompts.push_back({"{dpad:lr}", "Change"});
			out.prompts.push_back({"{circle}", leave});
			out.prompts.push_back({"{dpad:ud}", "Move"});
			return out;
		}

		std::mutex shown_mutex;
		view shown_view;
	} // namespace

	connection_line connection(const view& menu, const live_stats::snapshot& stats)
	{
		if (!stats.generation || stats.mode != live_stats::mode_session)
			return {};
		if (menu.top && menu.online)
			return {live_stats::delay_text(stats), live_stats::net_bars(stats)};
		if (menu.controls)
			return {set_notices::connection_words(stats.input_delay, stats.depth_recent, stats.relayed != 0)};
		return {};
	}

	view make_view(const model& m, const controller& c, run_kind run)
	{
		view out;
		out.open = c.open;
		out.revision = c.revision;
		out.run = run;
		out.has_top = c.has_top;
		switch (c.level)
		{
		case page::controls: return controls_view(m, c, std::move(out));
		case page::top: return top_view(m, c, std::move(out));
		case page::settings: break;
		}
		return rows_view(m, c, std::move(out));
	}

	void publish(view value)
	{
		std::lock_guard lock(shown_mutex);
		shown_view = std::move(value);
	}

	view load()
	{
		std::lock_guard lock(shown_mutex);
		return shown_view;
	}
} // namespace pbd::settings_menu
