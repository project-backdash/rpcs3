#include "pbd_test.h"
#include "Emu/PBD/platform/display/pbd_clip_controls.h"
#include "settings_menu_fixture.h"
#include "Emu/PBD/platform/display/pbd_settings_input.h"

#include "Emu/PBD/core/display/pbd_settings_controller.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/display/pbd_settings_layout.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/display/pbd_settings_view.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace pbd::settings_menu;
using pbd::test::at;
using pbd::test::check;
using pbd::test::sample_model;

namespace
{
	std::uint32_t at_entry(entry e)
	{
		return static_cast<std::uint32_t>(e);
	}

	// An online set's model as the window keeps it: local indicator settings and this seat's delay from the game's board.
	model online_model(const pbd::set_delay::board_view& board)
	{
		model m;
		m.online = true;
		set_delay_board(m, board, false);
		return m;
	}
} // namespace

PBD_TEST(PbdPauseMenu, ThePauseMenuOpensOnReturnToGame)
{
	auto m = sample_model();
	controller c;
	// Esc opens on the top level, always on Return to Game.
	c.top_focus = 3;
	c.show(0, true);
	check(c.open && c.has_top && c.level == page::top && c.top_focus == 0, "Esc opens on Return to Game");
	const auto v = make_view(m, c, run_kind::practice);
	check(v.top && v.top_focus == 0 && v.prompts.size() == 3,
		"the top level's view");
	check(c.poll(m, cross, 0) == effect::close && !c.open, "Cross on Return to Game closes");
	c.show(0, true);
	check(c.poll(m, circle, 10) == effect::close && !c.open, "Circle on the top level returns to the game");
}

PBD_TEST(PbdPauseMenu, TheFocusStopsAtBothEndsOfThePauseMenu)
{
	auto m = sample_model();
	controller c;
	// The pause menu's rows, in order (without clips, no recording row); Down from Return to Game reaches each in turn and stops
	// at Exit Game, and Up stops at Return to Game, so Exit Game is never one press from where the menu opens.
	const auto rows = shown_entries(m);
	const auto shown = static_cast<std::uint32_t>(rows.size());
	check(shown == 5 && rows[2] == entry::online_strip && rows[3] == entry::launcher && rows[4] == entry::quit, "without clips the recording row is not shown");
	c.show(0, true);
	const auto v = make_view(m, c, run_kind::practice);
	check(v.entries.size() == rows.size() && v.top_focus == 0,
		"the view lists the rows shown");
	for (std::uint32_t i = 1; i <= shown; ++i)
	{
		c.poll(m, down, 150 + i * 2);
		c.poll(m, 0, 151 + i * 2);
		check(c.top_focus == at_entry(rows[std::min(i, shown - 1)]), "Down moves through the rows and stops at Exit Game");
	}
	for (std::uint32_t i = 1; i <= shown; ++i)
	{
		c.poll(m, up, 170 + i * 2);
		c.poll(m, 0, 171 + i * 2);
		check(c.top_focus == at_entry(rows[shown - 1 - std::min(i, shown - 1)]), "Up moves back and stops at Return to Game");
	}
	// A held Up repeats but still stops at Return to Game.
	c.poll(m, up, 190);
	c.poll(m, up, 190 + 2000);
	check(c.top_focus == at_entry(entry::resume), "a held Up never wraps to Exit Game");
	c.poll(m, 0, 2200);
	check(c.wheel(m, true) == effect::none && c.top_focus == at_entry(entry::resume), "the wheel stops at Return to Game too");
}

PBD_TEST(PbdPauseMenu, LeavingTheSettingsPageGoesBackToThePauseMenu)
{
	auto m = sample_model();
	controller c;
	c.show(0, true);
	// Settings opens the settings page; Circle and its Back row go back up, applying the video rows; START closes.
	c.top_focus = at_entry(entry::settings);
	check(c.poll(m, cross, 40) == effect::none && c.level == page::settings && c.open, "Cross on Settings opens the page");
	c.focus = at(row::resolution);
	c.poll(m, 0, 41);
	c.poll(m, cross, 42);
	c.poll(m, 0, 43);
	check(c.poll(m, cross, 44) == effect::apply && c.level == page::top && c.open, "Confirm applies and leaves Settings for the pause menu");
	c.poll(m, 0, 45);
	c.poll(m, cross, 46);
	c.poll(m, 0, 47);
	c.poll(m, 0, 50);
	const auto v = make_view(m, c, run_kind::practice);
	check(!v.top && v.has_top, "under the top level the last row is Back");
	check(c.poll(m, circle, 60) == effect::apply && c.level == page::top && c.open, "Circle goes back up and applies the video rows");
	c.poll(m, 0, 70);
	c.poll(m, cross, 80);
	c.poll(m, 0, 90);
	c.focus = at(row::close);
	check(c.poll(m, cross, 100) == effect::apply && c.level == page::top, "the Back row goes up too");
	c.poll(m, 0, 110);
	c.poll(m, cross, 120);
	c.poll(m, 0, 130);
	check(c.poll(m, start, 140) == effect::close && !c.open, "START closes from the settings page");
}

PBD_TEST(PbdPauseMenu, WithoutAPauseMenuCircleClosesTheSettings)
{
	auto m = sample_model();
	controller c;
	// Opened from Practice's Settings row (or with no request file) there is no top level: Circle closes.
	c.show(0, false);
	check(!c.has_top && c.level == page::settings && c.poll(m, circle, 300) == effect::close, "no top level: Circle closes");
}

PBD_TEST(PbdPauseMenu, ReturnToLauncherAndExitGameAskTheLauncher)
{
	auto m = sample_model();
	controller c;
	// Return to Launcher: the menu stays up saying so and takes nothing more until the run ends.
	c.show(0, true);
	c.top_focus = at_entry(entry::launcher);
	check(c.poll(m, cross, 200) == effect::navigate && c.leaving && c.open && c.chosen() == entry::launcher, "Return to Launcher asks the launcher");
	c.poll(m, 0, 210);
	check(c.poll(m, circle, 220) == effect::none && c.poll(m, down, 230) == effect::none && c.top_focus == at_entry(entry::launcher) && c.open,
		"no input once a leaving row is chosen");
	auto v = make_view(m, c, run_kind::replay);
	check(v.leaving && v.prompts.empty(), "leaving says so, with no controls");
	const std::string notice = "launcher request failed";
	c.cancel_leave(notice);
	v = make_view(m, c, run_kind::replay);
	check(!c.leaving && v.help == notice, "a failed request says so and takes input again");
	c.poll(m, 0, 235);
	c.poll(m, down, 240);
	check(c.top_focus == at_entry(entry::quit),
		"the next press clears the notice");

	// Exit Game asks at once, with no question of its own: the menu always opens on Return to Game.
	c.poll(m, 0, 245);
	check(c.poll(m, cross, 250) == effect::navigate && c.leaving && c.chosen() == entry::quit, "Exit Game asks the launcher");
}

PBD_TEST(PbdPauseMenu, OnlyTheLeavingRowsWriteARequest)
{
	// The two leaving rows name what they ask of the launcher; the two in-game rows write nothing.
	for (const auto& [destination, target] : {std::pair{entry::launcher, "launcher"}, std::pair{entry::quit, "quit"}})
	{
		const auto decoded = pbd::json::json_parser(navigate_json(destination)).parse();
		check(decoded.value);
		check(pbd::json::is(decoded.value->find("schema"), "pbd-navigate-1"));
		check(pbd::json::is(decoded.value->find("target"), target));
	}
	check(navigate_json(entry::resume).empty() && navigate_json(entry::settings).empty() && navigate_json(entry::record).empty(),
		"the in-game rows write no request");
	const std::array<std::string_view, entry_count> targets{"", "", "", "", "", "", "launcher", "quit"};
	check(entry_targets == targets, "each row's launcher target");
}

PBD_TEST(PbdPauseMenu, ThePointerFocusesAndChoosesAPauseMenuRow)
{
	auto m = sample_model();
	controller c;
	const auto shown = static_cast<std::uint32_t>(shown_entries(m).size());
	c.show(0, true);
	const auto centre = [](rect r)
	{
		return std::pair{r.x + r.w / 2.f, r.y + r.h / 2.f};
	};
	auto [sx, sy] = centre(entry_rect(1, shown));
	check(c.pointer(m, sx, sy, false) == effect::none && c.top_focus == at_entry(entry::settings) && c.level == page::top, "hovering a row focuses it");
	check(c.pointer(m, sx, sy, true) == effect::none && c.level == page::settings, "a click on Settings opens the page");
	check(c.back(m) == effect::apply && c.level == page::top, "a right click goes back up");
	auto [ex, ey] = centre(entry_rect(shown - 1, shown));
	check(c.pointer(m, ex, ey, true) == effect::navigate && c.leaving && c.chosen() == entry::quit,
		"a click on Exit Game asks the launcher");
	check(c.pointer(m, sx, sy, true) == effect::none, "the pointer does nothing once a leaving row is chosen");
}

PBD_TEST(PbdPauseMenu, TheLeavingRowsSitApartInThePanel)
{
	check(entry_top(1, 4) - entry_top(0, 4) == row_pitch && entry_top(2, 4) - entry_top(1, 4) == row_pitch + close_gap &&
			  entry_top(3, 4) - entry_top(2, 4) == row_pitch,
		"the two leaving rows sit apart below Return to Game and Settings");
	check(entry_top(2, 5) - entry_top(1, 5) == row_pitch && entry_top(3, 5) - entry_top(2, 5) == row_pitch + close_gap &&
			  entry_top(4, 5) - entry_top(3, 5) == row_pitch,
		"with the recording row, the gap stays above the two leaving rows");
	for (std::uint32_t i = 0; i < entry_count; ++i)
		check(entry_rect(i, entry_count).y + entry_rect(i, entry_count).h <= row_top(row_count - 1) + row_height,
			"the rows fit the settings page's list column");
}

// Offline play opens the menu only as asked for, and never beside a session: a session's own menu and rules come first.
PBD_TEST(PbdPauseMenu, OfflinePlayIsAskedForByOneAndNeverInASession)
{
	using pbd::session_mode::offline_play_requested;
	check(offline_play_requested("1", nullptr) && offline_play_requested("1", "0"), "PBD_OFFLINE_PLAY=1 asks for it");
	check(!offline_play_requested(nullptr, nullptr) && !offline_play_requested("", nullptr) &&
			  !offline_play_requested("true", nullptr),
		"only the value 1 asks for it");
	check(!offline_play_requested("1", "1"), "a session is never offline play");
}

PBD_TEST(PbdPauseMenu, CustomizeStartOpensOnceAndNeverLeaksOrReopensOnClose)
{
	struct restore_flags
	{
		bool claimed = claim().exchange(false);
		bool requested = pbd::settings_menu::detail::shared.top_open_requested.exchange(false);
		~restore_flags()
		{
			claim().store(claimed);
			pbd::settings_menu::detail::shared.top_open_requested.store(requested);
		}
	} saved;
	request_top_open();
	check(take_top_open_request(), "Home opens the top level");
	claim().store(true);
	request_top_open();
	claim().store(false);
	check(!take_top_open_request(), "a Home press owned by the menu cannot reopen it after Return to Game");
	word previous = 0;
	customize_start(false, start, previous);
	check(!claimed() && !take_top_open_request(), "Start elsewhere stays with its game");
	customize_start(true, 0, previous);
	customize_start(true, start, previous);
	check(claimed() && take_top_open_request(), "the opening press is owned before the guest read");
	auto m = sample_model();
	controller c;
	c.show(start, true);
	check(c.poll(m, start, 1) == effect::none && c.open, "the held opening press cannot also close the menu");
	customize_start(true, start, previous);
	check(!take_top_open_request(), "holding Start queues no second menu");
	customize_start(true, 0, previous);
	c.poll(m, 0, 2);
	customize_start(true, start, previous);
	check(!take_top_open_request() && c.poll(m, start, 3) == effect::close);
	claim().store(false);
	customize_start(true, start, previous);
	check(!take_top_open_request(), "the closing hold cannot reopen after releasing the claim");
	customize_start(true, 0, previous);
	customize_start(true, start, previous);
	check(claimed() && take_top_open_request(), "a later fresh Start opens normally");
}

// Where clips can record, the top level offers Start recording below Settings, with the rows that stay in the game. Choosing it
// closes the menu as Return to Game does and asks for the recording; while one runs the row says Stop recording.
PBD_TEST(PbdPauseMenu, TheRecordingRowStartsAndStopsARecording)
{
	auto m = sample_model();
	controller c;
	check(set_clips(m, true, false) && !set_clips(m, true, false), "a change of the clips state is reported once");
	const auto rows = shown_entries(m);
	// Offline every row shows but the online set's own two, Input Delay and Controls.
	const auto offline_rows = entry_count - 2;
	check(rows.size() == offline_rows && rows[2] == entry::record, "with clips every row shows, recording third");
	c.show(0, true);
	auto v = make_view(m, c, run_kind::practice);
	check(v.entries.size() == offline_rows && v.entries[2] == "Start recording");
	c.poll(m, down, 10);
	c.poll(m, 0, 20);
	c.poll(m, down, 30);
	c.poll(m, 0, 40);
	v = make_view(m, c, run_kind::practice);
	check(c.chosen() == entry::record && v.top_focus == 2 && v.help == entry_help(entry::record, run_kind::practice), "Down twice reaches it");
	check(c.poll(m, cross, 50) == effect::record && !c.open, "Cross closes the menu and asks for the recording");

	check(set_clips(m, true, true) && m.recording, "a recording runs");
	c.show(0, true);
	v = make_view(m, c, run_kind::replay);
	check(v.entries.size() == offline_rows && v.entries[2] == "Stop recording");
	check(entry_help(entry::record, run_kind::replay, true) != entry_help(entry::record, run_kind::replay));
	const rect r = entry_rect(2, offline_rows);
	check(c.pointer(m, r.x + r.w / 2.f, r.y + r.h / 2.f, true) == effect::record && !c.open, "a click on the row acts as Cross");
}

PBD_TEST(PbdPauseMenu, LosingTheRecordingRowMovesTheFocusToSettings)
{
	auto m = sample_model();
	controller c;
	set_clips(m, true, true);
	const auto offline_rows = shown_entries(m).size();
	// Clips that can no longer record take the row away; a focus left on it is on Settings, the row above.
	c.show(0, true);
	c.top_focus = at_entry(entry::record);
	check(set_clips(m, false, true) && !m.clips && !m.recording, "no clips, no recording");
	const auto v = make_view(m, c, run_kind::practice);
	check(v.entries.size() == offline_rows - 1 && v.top_focus == 1 && c.focused_entry(m) == entry::settings, "the focus falls back to Settings");
	check(c.poll(m, cross, 60) == effect::none && c.level == page::settings, "Cross then opens Settings");
}

PBD_TEST(PbdPauseMenu, PracticeChoosesHowLongTheChallengeListStays)
{
	auto m = sample_model();
	controller c;
	c.show(0, true);
	const auto initial = make_view(m, c, run_kind::practice);
	check(std::find(initial.entries.begin(), initial.entries.end(), "Challenge list: Fade after 5 seconds") != initial.entries.end());
	// The row is absent from replays, spectating and offline play.
	for (const auto run : {run_kind::replay, run_kind::spectating, run_kind::offline, run_kind::online_set})
	{
		m.practice = false;
		const auto v = make_view(m, c, run);
		for (const auto& line : v.entries)
			check(line.find("Challenge list") == std::string::npos);
	}
	m.practice = true;
	c.top_focus = static_cast<std::uint32_t>(entry::online_strip);
	for (const auto id : {"always", "fade-3", "fade-5", "fade-10", "hide"})
	{
		m.start.online_strip = "fade-5";
		m.current.online_strip = id;
		const auto decoded = pbd::json::json_parser(changes_json(m)).parse();
		check(decoded.value);
		if (std::string_view(id) != "fade-5")
			check(changes_json(m).find("\"game\":{\"practiceOnlineStrip\":\"" + std::string(id) + "\"}") != std::string::npos);
		else
			check(changes_json(m).find("practiceOnlineStrip") == std::string::npos);
	}
	m.current.online_strip = "fade-5";
	check(c.press(m, left) == effect::strip);
	check(m.current.online_strip == "fade-3");
	check(c.press(m, cross) == effect::none);
	check(c.dropdown);
	c.option_focus = 4;
	check(c.press(m, cross) == effect::strip);
	check(!c.dropdown && c.level == page::top && m.current.online_strip == "hide");
	check(navigate_json(entry::online_strip).empty());
}

PBD_TEST(PbdPauseMenu, OnlineStripSavedChoiceAndMenuState)
{
	for (const auto id : {"always", "fade-3", "fade-5", "fade-10", "hide"})
		check(saved_online_strip("{\"game\":{\"practiceOnlineStrip\":\"" + std::string(id) + "\"}}") == id, id);
	for (const auto text : {"", "{}", "null", "{\"game\":{\"practiceOnlineStrip\":true}}", "{\"game\":{\"practiceOnlineStrip\":\"fade-4\"}}"})
		check(saved_online_strip(text) == "fade-5", text);
	check(menu_state_json(true, false) == "{\"schema\":\"pbd-game-menu-state-1\",\"open\":true,\"front\":false}\n");
}

PBD_TEST(PbdPauseMenu, OnlineStripCanReturnToSessionStartingChoice)
{
	auto m = sample_model();
	check(changes_json(m).find("\"stripRevision\":0") != std::string::npos);
	controller c;
	c.show(0, true);
	c.top_focus = at_entry(entry::online_strip);
	check(c.press(m, left) == effect::strip);
	check(changes_json(m).find("\"practiceOnlineStrip\":\"fade-3\"") != std::string::npos);
	check(c.press(m, right) == effect::strip);
	check(m.current.online_strip == m.start.online_strip);
	check(changes_json(m).find("\"practiceOnlineStrip\":\"fade-5\"") != std::string::npos,
		"the launcher already saved the earlier choice, so returning to the starting choice needs an explicit patch");
}

PBD_TEST(PbdPauseMenu, OnlineStripPointerChoicesAndCancel)
{
	auto m = sample_model();
	controller c;
	c.show(0, true);
	const auto entries = shown_entries(m);
	const auto found = std::find(entries.begin(), entries.end(), entry::online_strip);
	check(found != entries.end());
	const auto at = static_cast<std::uint32_t>(found - entries.begin());
	const auto bounds = entry_rect(at, static_cast<std::uint32_t>(entries.size()));
	check(c.pointer(m, bounds.x + 20.f, bounds.y + 10.f, true) == effect::none && c.dropdown);
	const auto v = make_view(m, c, run_kind::practice);
	check(v.top && v.dropdown && v.options.size() == 5 && v.option_current == 2);
	const auto hide = option_rect(v.stack_top, 4);
	check(c.pointer(m, hide.x + 10.f, hide.y + 10.f, true) == effect::strip);
	check(m.current.online_strip == "hide" && c.level == page::top && !c.dropdown);
	check(c.press(m, cross) == effect::none && c.dropdown);
	check(c.press(m, circle) == effect::none && !c.dropdown && c.open);
	check(m.current.online_strip == "hide");
}

PBD_TEST(PbdPauseMenu, LauncherStripRefreshesBeforeFirstOpenAndSupersedesMenuEdits)
{
	for (const bool edited : {false, true})
	{
		auto m = sample_model();
		m.strip_edited = edited;
		m.current.online_strip = edited ? "fade-3" : "fade-5";
		set_launcher_strip("hide", 17);
		check(refresh_launcher_strip(m));
		check(m.start.online_strip == "hide" && m.current.online_strip == "hide" && m.applied.online_strip == "hide");
		check(!m.strip_edited && m.strip_revision == 17);
		m.current.volume = 35;
		check(changes_json(m).find("practiceOnlineStrip") == std::string::npos);
		check(changes_json(m).find("\"stripRevision\":17") != std::string::npos);
		controller c;
		c.show(0, true);
		const auto v = make_view(m, c, run_kind::practice);
		check(std::find(v.entries.begin(), v.entries.end(), "Challenge list: Hide") != v.entries.end());
		c.top_focus = at_entry(entry::online_strip);
		check(c.press(m, left) == effect::strip);
		check(!refresh_launcher_strip(m), "the same launcher revision cannot erase a later menu choice");
		check(changes_json(m).find("practiceOnlineStrip") != std::string::npos);
	}
}

// The Input Delay row shows only where the game publishes a delay this seat can change or a locked one: an online set opens on
// its own three rows, and nothing else shows it.
PBD_TEST(PbdPauseMenu, TheDelayRowShowsOnlyInPeerSessions)
{
	auto m = sample_model();
	check(!set_delay_board(m, {}, false) && !shows(m, entry::delay), "no board, no row");
	check(shown_entries(m).front() == entry::resume);
	auto online = online_model({2, 2, 0, true, false, true});
	check(shown_entries(online) == std::vector<entry>{entry::delay, entry::resume, entry::controls, entry::settings}, "an online set's rows");
	controller c;
	c.show(0, true);
	check(c.focused_entry(online) == entry::delay, "the menu opens on Input Delay");
	const auto v = make_view(online, c, run_kind::online_set);
	check(v.delay_row && v.entries.front() == "Input Delay" && v.delay_value == 2 && !v.delay_locked && v.top_focus == 0);
	check(v.help.empty() && v.prompts.front().label == "Change", "the row has no sentence, only its controls");
	auto hidden = online_model({});
	check(shown_entries(hidden) == std::vector<entry>{entry::resume, entry::controls, entry::settings} && c.focused_entry(hidden) == entry::resume);
}

PBD_TEST(PbdPauseMenu, OnlineSettingsOnlyOfferLocalIndicators)
{
	auto m = online_model({1, 1, 0, true, true, false});
	controller c;
	c.show(0, true);
	const auto plate = online_entry_rect(3, 0);
	check(c.pointer(m, plate.x + 4, plate.y + 4, true) == effect::none && c.level == page::settings);
	const auto v = make_view(m, c, run_kind::online_set);
	check(v.row_count == 4 && v.rows[0].label == "Combo Counter" && v.rows[1].label == "Punish" &&
		  v.rows[2].label == "Counter Hit" && v.rows[3].label == "Back" && v.help.empty());
	const auto box = row_rect(1, 4);
	check(c.pointer(m, box.x + 4, box.y + 4, true) == effect::none && c.dropdown && c.focused(m) == row::punish);
	check(c.press(m, down) == effect::none && c.press(m, cross) == effect::indicators && !m.current.indicators.punish);
	check(c.level == page::settings && m.delay.value == 1 && m.delay.locked);
	check(c.press(m, circle) == effect::apply && c.level == page::top);
}

// Ranked: the row stays in view with its value, dimmed, and the focus passes over it.
PBD_TEST(PbdPauseMenu, RankedShowsTheDelayLocked)
{
	auto m = online_model({1, 1, 0, true, true, false});
	controller c;
	c.show(0, true);
	check(c.focused_entry(m) == entry::resume, "the menu opens on Return to Game");
	c.top_focus = at_entry(c.focused_entry(m));
	check(c.press(m, up) == effect::none && c.focused_entry(m) == entry::resume, "Up never reaches the locked row");
	check(c.press(m, left) == effect::none && c.press(m, right) == effect::none && m.delay.value == 1);
	check(!step_delay(m, true) && m.delay.value == 1);
	const auto v = make_view(m, c, run_kind::online_set);
	check(v.delay_row && v.delay_locked && v.delay_value == 1 && v.top_focus == 1);
	check(c.pointer(m, online_entry_rect(0, 0).x + 4.f, online_entry_rect(0, 0).y + 4.f, true) == effect::none && c.focused_entry(m) == entry::resume,
		"a click on the locked row does nothing");
}

// Left and Right change the value one frame at a time, between the floor and five, and hand it to the game.
PBD_TEST(PbdPauseMenu, TheDelayRowHandsItsRequestToTheGame)
{
	auto m = online_model({1, 1, 1, true, false, true});
	controller c;
	c.show(0, true);
	c.release_required = false;
	check(c.press(m, left) == effect::none && m.delay.value == 1, "the floor");
	for (std::uint32_t expected = 2; expected <= 5; ++expected)
		check(c.press(m, right) == effect::delay && m.delay.value == expected);
	check(c.press(m, right) == effect::none && m.delay.value == 5, "five at most");
	check(c.press(m, cross) == effect::none && c.open, "Cross on the row does nothing");
	check(c.press(m, down) == effect::none && c.focused_entry(m) == entry::resume);
	check(c.press(m, down) == effect::none && c.focused_entry(m) == entry::controls);
	check(c.press(m, cross) == effect::none && c.level == page::controls, "Controls opens its page");
	check(c.press(m, circle) == effect::none && c.level == page::top, "and Back returns to the online rows");
}

PBD_TEST(PbdPauseMenu, ClicksOnTheTwoDelayArrowsStepTheFocusedSeat)
{
	for (const auto side : {0u, 1u})
	{
		auto m = online_model({2, 2, 1, true, false, true, side});
		controller c;
		c.show(0, true);
		c.press(m, down);
		const auto plate = online_entry_rect(0, side);
		const float x = plate.x + (side ? 64.f : plate.w - 64.f);
		const float y = plate.y + pbd::set_notices::layout::row_label_y;
		check(c.pointer(m, x + 30.f, y, false) == effect::none && m.delay.value == 2 && c.focused_entry(m) == entry::delay);
		check(c.pointer(m, x, y, true) == effect::none && c.pointer(m, plate.x + plate.w / 2.f, y, true) == effect::none);
		check(c.pointer(m, x + 30.f, y, true) == effect::delay && m.delay.value == 3, "right chevron");
		check(c.pointer(m, x - 30.f, y, true) == effect::delay && m.delay.value == 2, "left chevron");
		check(c.pointer(m, x - 30.f, y, true) == effect::delay && m.delay.value == 1);
		check(c.pointer(m, x - 30.f, y, true) == effect::none && m.delay.value == 1, "floor");
		set_delay_board(m, {5, 5, 1, true, false, true, side}, false);
		check(c.pointer(m, x + 30.f, y, true) == effect::none && m.delay.value == 5, "ceiling");
		set_delay_board(m, {2, 2, 1, true, true, false, side}, false);
		check(c.pointer(m, x + 30.f, y, true) == effect::none && c.pointer(m, x - 30.f, y, true) == effect::none && m.delay.value == 2);
	}
}

// The board is the game's own record, written with the connection details off; a value the menu asked for stands until the
// game takes it.
PBD_TEST(PbdPauseMenu, TheDelayRowReadsWithoutLiveStats)
{
	pbd::set_delay::publish({3, 4, 0, true, false, true});
	model m;
	m.online = true;
	check(set_delay_board(m, pbd::set_delay::load(), false) && m.delay.shown && m.delay.value == 4, "the value a change is heading to");
	m.delay.value = 5;
	check(!set_delay_board(m, pbd::set_delay::load(), true) && m.delay.value == 5, "an asked value is not replaced");
	pbd::set_delay::request(5);
	check(pbd::set_delay::request_waiting() && pbd::set_delay::take_request() == 6 && !pbd::set_delay::request_waiting());
	pbd::set_delay::publish({});
}

PBD_TEST(PbdPauseMenu, ARefreshDuringTheRequestHandoffKeepsTheLastClick)
{
	namespace delay = pbd::set_delay;
	delay::reset();
	delay::publish({2, 2, 1, true, false, true});
	auto m = online_model(delay::load());
	check(step_delay(m, false));
	delay::request(m.delay.value);
	check(delay::take_request() == 2);
	// The window polls after the game takes the request and before it republishes the pending step.
	set_delay_board(m, delay::load(), delay::request_waiting());
	check(m.delay.value == 1 && delay::load().current == 2, "keep the choice through the handoff");
	check(step_delay(m, true) && m.delay.value == 2);
	delay::request(m.delay.value);
	delay::publish({2, 1, 1, true, false, true});
	check(delay::take_request() == 3);
	set_delay_board(m, delay::load(), delay::request_waiting());
	check(m.delay.value == 2, "publishing the older choice cannot erase the new click");
	delay::reset();
}

// An online set's menu opens on the player's own side, where the set panels put theirs, and the pointer finds its rows there.
PBD_TEST(PbdPauseMenu, TheOnlineRowsSitOnThePlayersOwnSide)
{
	auto m = online_model({1, 1, 0, true, false, true, 1});
	controller c;
	c.show(0, true);
	check(make_view(m, c, run_kind::online_set).side == 1 && make_view(m, c, run_kind::replay).online,
		"a held game bound to a set draws the online rows whatever it started as");
	const auto plate = online_entry_rect(2, 1);
	check(plate.x > 640.f && online_entry_rect(2, 0).x < 640.f, "right and left plates mirror");
	check(c.pointer(m, plate.x + 4.f, plate.y + 4.f, false) == effect::none && c.focused_entry(m) == entry::controls,
		"hovering the right-hand Controls plate focuses it");
	check(c.pointer(m, online_entry_rect(2, 0).x + 4.f, online_entry_rect(2, 0).y + 4.f, false) == effect::none &&
			  c.focused_entry(m) == entry::controls,
		"the other side's plate is empty");
}

PBD_TEST(PbdPauseMenu, StoppingAtTheTimeLimitDoesNotStartAgain)
{
	auto m = sample_model();
	controller c;
	set_clips(m, true, true);
	c.show(0, true);
	c.top_focus = at_entry(entry::record);
	check(pbd::clips::refresh_row(c, m, true, false));
	check(c.poll(m, cross, 10) == effect::none && c.open);
	check(c.poll(m, cross, 20) == effect::none);
	c.poll(m, 0, 30);
	check(c.poll(m, cross, 40) == effect::record);
}

PBD_TEST(PbdPauseMenu, OnlyBackgroundRecordingOwnsTheSaveShortcut)
{
	unsigned takes = 0, releases = 0;
	bool registered = false;
	for (bool enabled : {false, true, true, false, false, true})
	{
		registered = pbd::clips::sync_save_key(enabled, registered, [&]
			{
				++takes;
				return true;
			},
			[&]
			{
				++releases;
			});
		check(registered == enabled);
	}
	check(takes == 2 && releases == 1);
}

PBD_TEST(PbdPauseMenu, LosingRecordCannotRedirectDownAndCrossToLeave)
{
	auto m = sample_model();
	controller c;
	set_clips(m, true, false);
	c.show(0, true);
	c.top_focus = at_entry(entry::settings);
	check(pbd::clips::refresh_row(c, m, false, false));
	const auto poll = [&](word held, unsigned now, unsigned composed)
	{
		check(poll_rows(c, m, held, now, rows_settled(10, composed, now)) != effect::navigate);
	};
	poll(down, 10, 9);
	check(c.focused_entry(m) == entry::settings);
	poll(cross, 18, 17);
	check(!rows_settled(10, 17, 18) && !rows_settled(10, 9, 300));
	poll(cross, 300, 299);
	check(!c.leaving && c.level == page::top);
	poll(0, 308, 299);
	poll(cross, 316, 299);
	check(c.level == page::settings);
}
