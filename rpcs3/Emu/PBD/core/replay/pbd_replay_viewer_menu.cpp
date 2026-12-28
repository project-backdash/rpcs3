#include "Emu/PBD/core/replay/pbd_replay_viewer_menu.h"

namespace pbd::replay_viewer
{
	namespace
	{
		void add_menu_row(menu_view& v, std::string label, std::string value = {}, tone value_tone = tone::plain, std::string help = {})
		{
			if (v.count < v.rows.size())
				v.rows[v.count++] = {std::move(label), std::move(value), std::move(help), value_tone};
		}

		std::string display_state_text(bool on)
		{
			return std::string(on ? "On" : "Off");
		}

		bool takeover_dialog(menu_view& v, const snapshot& s)
		{
			if (s.takeover == pbd::replay_takeover::phase::end_prompt)
			{
				v.kind = menu_view::shape::dialog;
				v.title = "Try this moment again?";
				v.lines[0] = s.bookmarked == bookmark_state::saving ? "Saving replay bookmark..." :
				             s.bookmarked == bookmark_state::saved  ? "Replay bookmark saved." :
				             s.bookmarked == bookmark_state::failed ? "Could not save the bookmark. Try again." :
				                                                      "Saving this situation to Practice is not available yet.";
				add_menu_row(v, "Try Again");
				add_menu_row(v, "Return to Replay");
				add_menu_row(v, "Bookmark This Moment");
				v.focus = s.take_choice;
				return true;
			}
			return false;
		}

		void playback_rows(menu_view& v, const snapshot& s, page menu)
		{
			v.title = menu == page::playback ? "REPLAY" : "TAKE CONTROL";
			const auto rows = options_for(menu, s.takeover);
			for (std::uint32_t i = 0; i < rows.count; ++i)
			{
				switch (rows.rows[i])
				{
				case option::resume: add_menu_row(v, "Resume", {}, tone::plain, "Close the menu and play."); break;
				case option::take_left:
					add_menu_row(v, "Take Control: Player 1", {}, tone::plain, "Play Player 1 from here. Player 2 follows the replay.");
					break;
				case option::take_right:
					add_menu_row(v, "Take Control: Player 2", {}, tone::plain, "Play Player 2 from here. Player 1 follows the replay.");
					break;
				case option::speed:
					add_menu_row(v, "Playback Speed", speed_text(s.speed), s.speed == 2 ? tone::default_value : tone::changed, "Choose the playback speed.");
					break;
				case option::rounds: add_menu_row(v, "Round Select", {}, tone::plain, "Jump to a round of this match."); break;
				case option::display: add_menu_row(v, "Display", {}, tone::plain, "Command history and frame data."); break;
				case option::retry: add_menu_row(v, "Try Again", {}, tone::plain, "Restart from the moment you took control."); break;
				case option::return_replay: add_menu_row(v, "Return to Replay", {}, tone::plain, "Give control back and watch on."); break;
				case option::launcher: add_menu_row(v, "Return to Launcher", {}, tone::plain, "Stop the replay and go back to the launcher."); break;
				case option::quit: add_menu_row(v, "Exit Game", {}, tone::plain, "Stop the replay and close Project Backdash."); break;
				}
			}
		}

		void playback_speed_rows(menu_view& v, const snapshot& s)
		{
			v.title = "PLAYBACK SPEED";
			for (std::uint32_t i = 0; i < 5; ++i)
				add_menu_row(v, speed_text(i), i == s.speed ? "Current" : i == 2 ? "Default" :
																				   "",
					i == s.speed ? tone::changed : tone::default_value,
					"Playback speed for this replay.");
		}

		void round_rows(menu_view& v, const snapshot& s)
		{
			v.title = "ROUND SELECT";
			if (!s.count)
				v.note = "No recorded round boundaries yet.";
			else
			{
				v.first = s.choice > 5 ? s.choice - 5 : 0;
				for (std::uint32_t i = v.first; i < std::min(s.count, v.first + 8); ++i)
					add_menu_row(v, "Round " + std::to_string(s.rounds[i]));
			}
		}

		void display_rows(menu_view& v, const snapshot& s)
		{
			v.title = "DISPLAY";
			for (std::uint32_t side = 0; side < 2; ++side)
			{
				const bool on = s.history_shown[side];
				add_menu_row(v, side ? "P2 Command History" : "P1 Command History", display_state_text(on), on ? tone::changed : tone::default_value,
					side ? "Show Player 2's inputs." : "Show Player 1's inputs.");
			}
			add_menu_row(v, "Frame Data", display_state_text(s.frame_panel), s.frame_panel ? tone::changed : tone::default_value,
				"Startup and frame advantage of each side's attacks.");
		}

		std::string seconds_text(std::uint32_t frames)
		{
			const auto tenths = (frames + 5) / 6;
			return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " s";
		}
	} // namespace

	menu_view menu_layout(const snapshot& s)
	{
		menu_view v;
		if (s.fast)
			return v;
		if (takeover_dialog(v, s))
			return v;
		const auto menu = static_cast<page>(s.menu);
		if (menu == page::none)
			return v;
		v.kind = menu_view::shape::list;
		v.focus = s.choice;
		switch (menu)
		{
		case page::takeover_options:
		case page::playback: playback_rows(v, s, menu); break;
		case page::speed: playback_speed_rows(v, s); break;
		case page::rounds: round_rows(v, s); break;
		case page::display: display_rows(v, s); break;
		default: break;
		}
		return v;
	}

	prompt_list prompts(const snapshot& s)
	{
		prompt_list p;
		const auto leave = [&]()
		{
			p.add("{start}+{select}", "Exit (Hold)", pointer_exit);
		};
		if (s.fast)
		{
			leave();
			return p;
		}
		if (s.takeover == pbd::replay_takeover::phase::end_prompt)
		{
			p.add("{cross}", "Confirm");
			p.add("{circle}", "Return to Replay");
			p.add("{dpad:ud}", "Move");
			leave();
			return p;
		}
		const auto view = menu_layout(s);
		if (view.kind == menu_view::shape::list)
		{
			const auto row = view.focus - view.first;
			if (view.focus >= view.first && row < view.count)
				p.add("{cross}", "Confirm");
			p.add("{circle}", "Back", pointer_options);
			if (view.count > 1)
				p.add("{dpad:ud}", "Move");
			leave();
			return p;
		}
		// The control bar's entries in order. The bar stops at the first entry that no longer fits, so the hold-to-leave entry (also
		// Return to Launcher in the menu) comes last. While a fighter is taken or ready, Up is the fighter's and the bar has no HUD.
		if (s.takeover == pbd::replay_takeover::phase::armed || s.takeover == pbd::replay_takeover::phase::controlling)
		{
			p.add("{start}", "Menu", pointer_options);
			if (s.takeover == pbd::replay_takeover::phase::controlling)
			{
				p.add("{select}+{cross}", "Retry");
				p.add("{select}+{circle}", "Return to Replay");
			}
			p.add("{select}", "Display");
			leave();
			return p;
		}
		// HUD comes straight after Pause/Play so it never runs off the bar. The stick clicks' glyphs say which side each takes,
		// and the short frame step keeps Menu on the bar while paused.
		p.add("{circle}", "Pause/Play");
		p.add("{dpad:u}", "HUD", pointer_view);
		p.add("{l3}/{r3}", "Take control");
		p.add("{triangle}", "Rounds");
		p.add("{l1}/{r1}", "Prev/Next Round");
		if (s.paused)
			p.add("{l2}/{r2}", "Prev/Next Frame");
		else
			p.add("{l2}/{r2}", "Speed");
		p.add("{start}", "Menu", pointer_options);
		p.add("{dpad:lr}", "Rewind/FF");
		leave();
		return p;
	}

	std::string help_line(const snapshot& s)
	{
		if (s.fast)
			return {};
		const auto view = menu_layout(s);
		if (view.kind == menu_view::shape::list)
		{
			const auto row = view.focus - view.first;
			return view.focus >= view.first && row < view.count ? view.rows[row].help : std::string{};
		}
		if (view.kind == menu_view::shape::none && s.takeover == pbd::replay_takeover::phase::armed)
		{
			if (!s.fighting)
				return "Wait for Fight!, then press a fresh fight input to take control.";
			const auto seconds = s.frames_left / 60;
			return "Press any fight input to take control for " + std::to_string(seconds) + (seconds == 1 ? " second." : " seconds.");
		}
		return {};
	}

	std::string status_line(const snapshot& s)
	{
		if (s.fast)
			return "Fast-forwarding to the replay moment";
		const std::string dot = "  \xC2\xB7  ";
		const auto seconds = s.frame / 60;
		std::string text = s.paused ? std::string("Paused") + dot + speed_text(s.speed) : std::string(speed_text(s.speed));
		if (s.round)
			text += dot + "Round " + std::to_string(s.round);
		return text + dot + std::to_string(seconds / 60) + (seconds % 60 < 10 ? ":0" : ":") + std::to_string(seconds % 60);
	}

	hud_parts parts(const snapshot& s, pbd::watch_view::view v, bool leaving)
	{
		hud_parts p;
		const bool open = menu_layout(s).kind != menu_view::shape::none;
		p.strip = pbd::watch_view::overlay_on(v) && s.strip.drawn();
		p.history = pbd::watch_view::controls_on(v);
		p.paused = pbd::watch_view::controls_on(v) && s.paused && !s.fast;
		p.bar = pbd::watch_view::controls_on(v) || open;
		p.help = !p.bar && !help_line(s).empty();
		p.leave = !p.bar && leaving;
		return p;
	}

	std::string badge_text(const snapshot& s)
	{
		if (s.fast || (s.takeover != pbd::replay_takeover::phase::armed && s.takeover != pbd::replay_takeover::phase::controlling))
			return {};
		const char* side = s.port == 2 ? "P2" : "P1";
		return (s.takeover == pbd::replay_takeover::phase::controlling ? std::string("You control ") + side : std::string(side) + " ready") + "  \xC2\xB7  " +
		       seconds_text(s.frames_left);
	}
} // namespace pbd::replay_viewer
