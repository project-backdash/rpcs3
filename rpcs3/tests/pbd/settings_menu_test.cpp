#include "pbd_test.h"
#include "settings_menu_fixture.h"
#include "test_switches.h"

#include "Emu/PBD/core/display/pbd_settings_controller.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/display/pbd_settings_layout.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/display/pbd_settings_view.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

using namespace pbd::settings_menu;
using pbd::test::at;
using pbd::test::check;
using pbd::test::sample_model;

PBD_TEST(PbdSettingsMenu, MatchIndicatorsDefaultOnAndKeepEachEditInTheLauncherPatch)
{
	using pbd::match_indicators::choices;
	check(saved_indicators("{}") == choices{} && saved_indicators("bad") == choices{});
	check(saved_indicators(R"({"game":{"comboCounter":false,"punish":"off","counterHit":false}})") == choices{false, true, false});
	auto m = sample_model();
	controller c;
	c.show(0);
	check(make_view(m, c, run_kind::practice).row_count == 8 && c.focused(m) == row::volume);
	check(std::none_of(settings_rows(m).begin(), settings_rows(m).end(), indicator_row));
	m.practice = false;
	check(changes_json(m).find("comboCounter") == std::string::npos);
	for (const auto run : {run_kind::offline, run_kind::replay, run_kind::spectating})
	{
		c.focus = 6;
		auto view = make_view(m, c, run);
		check(view.row_count == 11 && view.rows[6].label == "Combo Counter" && view.rows[7].label == "Punish" &&
			  view.rows[8].label == "Counter Hit" && view.rows[9].label == "Controller / Button assignments");
		for (const auto r : {row::combo_counter, row::punish, row::counter_hit})
		{
			check(c.focused(m) == r && row_help(r).empty() && when(r) == timing::now);
			check(c.press(m, right) == effect::indicators && value_text(m, r) == "Off");
			check(c.press(m, down) == effect::none);
		}
		check(changes_json(m).find(R"("game":{"comboCounter":false,"punish":false,"counterHit":false})") != std::string::npos);
		note_changes_sent(m);
		m.current.indicators = {};
		check(changes_json(m).find(R"("game":{"comboCounter":true,"punish":true,"counterHit":true})") != std::string::npos);
	}
}

PBD_TEST(PbdSettingsMenu, TakingControlsConsumesTheDeviceItself)
{
	request_controls_open("first");
	request_controls_open("second");
	check(take_controls_open_request() == "second");
	{
		std::lock_guard lock(pbd::settings_menu::detail::shared.controls_mutex);
		const std::optional<std::string> pending = pbd::settings_menu::detail::shared.controls_device;
		check(!pending);
	}
	check(!take_controls_open_request());
	request_controls_open("");
	check(take_controls_open_request() == "" && !take_controls_open_request());
}

PBD_TEST(PbdSettingsMenu, ClosingLeavesAHostFullscreenShortcutAlone)
{
	auto m = sample_model();
	m.applied.fullscreen = m.current.fullscreen = false;
	check(!toggle_window_on_close(m, true));
	m.current.fullscreen = true;
	check(toggle_window_on_close(m, false));
	check(!toggle_window_on_close(m, true));
}

PBD_TEST(PbdSettingsMenu, LauncherAudioRefreshesTheOpenMenuAndItsSavedBaseline)
{
	auto m = sample_model();
	m.current.volume = 35;
	launcher_audio(m, 60, true, 17);
	check(m.current.volume == 60 && m.applied.volume == 60 && m.start.volume == 60);
	check(value_text(m, row::volume) == "60 (Muted)");
	check(changes_json(m).find("masterVolume") == std::string::npos);
	check(changes_json(m).find("\"audioRevision\":17") != std::string::npos);
	m.current.vsync = true;
	check(changes_json(m).find("masterVolume") == std::string::npos);
	m.current.volume = 45;
	check(changes_json(m).find("\"masterVolume\":45") != std::string::npos);
	launcher_audio(m, 45, false);
	check(value_text(m, row::volume) == "45");
}

PBD_TEST(PbdSettingsMenu, TheSameMenuRevisionFollowsTheConnection)
{
	view menu;
	menu.open = menu.top = menu.online = true;
	pbd::live_stats::snapshot stats;
	stats.generation = stats.rtt_samples = 1;
	stats.mode = pbd::live_stats::mode_session;
	stats.input_delay = 2;
	stats.rtt_avg_us = 40000;
	const auto first = connection(menu, stats);
	check(first.bars == 4 && first.text == "Delay 2f");
	stats.game_slow = 1;
	check(connection(menu, stats).bars == 1 && connection(menu, stats) != first);
	stats.peer_delay = 4;
	check(connection(menu, stats).text == "Delay 2f  Opponent 3f");
	menu.top = false;
	menu.controls = true;
	const auto direct = connection(menu, stats);
	stats.relayed = 1;
	stats.depth_recent = 3;
	const auto relay = connection(menu, stats);
	check(relay != direct && relay.text.find("Relay") != std::string::npos && relay.text.find("Rollback 3f") != std::string::npos);
	stats.generation = 0;
	check(connection(menu, stats).text.empty());
}

PBD_TEST(PbdSettingsMenu, AVolumeKeyRefreshesAnIdleMenu)
{
	auto m = sample_model();
	controller c;
	c.show(0);
	const auto published = c.revision;
	c.volume_key(m, 85);
	check(c.revision != published && value_text(m, row::volume) == "85");
	check(m.applied.volume == 85 && changes_json(m).find("\"masterVolume\":85") != std::string::npos);
	const auto updated = c.revision;
	c.volume_key(m, 85);
	check(c.revision == updated);
}

PBD_TEST(PbdSettingsMenu, APressHeldAtTheOpeningDoesNothing)
{
	auto m = sample_model();
	controller c;
	// The Cross that opened the menu from Practice's row must not act in it.
	c.show(cross);
	check(c.open && c.release_required, "a press held at open must wait for its release");
	check(c.poll(m, cross, 0) == effect::none && c.focus == 0 && !c.dropdown, "the held press must not act");
	check(c.poll(m, 0, 10) == effect::none && !c.release_required, "the release frees the menu");
	check(c.poll(m, up, 20) == effect::none && c.focus == at(row::close), "Up from the first row wraps to Close");
	c.poll(m, 0, 30);
	check(c.poll(m, down, 40) == effect::none && c.focus == at(row::volume), "Down from Close wraps to Volume");
	c.poll(m, 0, 50);
}

PBD_TEST(PbdSettingsMenu, VolumeStepsByFiveAndIsHeardAtOnce)
{
	auto m = sample_model();
	controller c;
	c.show(0);
	// Volume: a 5-point grid, clamped to 0..100, heard at once.
	check(c.poll(m, right, 60) == effect::volume && m.current.volume == 85, "Right raises the volume by 5");
	check(c.poll(m, right, 100) == effect::none && m.current.volume == 85, "a held Right waits 400 ms before repeating");
	check(c.poll(m, right, 470) == effect::volume && m.current.volume == 90, "then it repeats");
	check(c.poll(m, right, 500) == effect::none, "the next repeat waits 90 ms");
	check(c.poll(m, right, 560) == effect::volume && m.current.volume == 95, "and repeats every 90 ms");
	c.poll(m, 0, 600);
	m.current.volume = 83;
	check(c.poll(m, left, 610) == effect::volume && m.current.volume == 80, "Left from 83 lands on the grid at 80");
	c.poll(m, 0, 620);
	m.current.volume = 100;
	check(c.poll(m, right, 630) == effect::none && m.current.volume == 100, "100 is the top");
	c.poll(m, 0, 640);
	check(when(row::volume) == timing::now && !pending(m, row::volume), "Volume applies now and never waits");
}

PBD_TEST(PbdSettingsMenu, AResolutionWaitsUntilTheMenuCloses)
{
	auto m = sample_model();
	controller c;
	c.show(0);
	// Resolution: Left/Right step through the launcher's sizes and stop at the ends; Cross opens the list on the size in use.
	c.focus = at(row::resolution);
	check(c.poll(m, right, 700) == effect::none && m.current.resolution == 133, "Right moves to the next size");
	check(pending(m, row::resolution), "a new size waits for the menu to close");
	c.poll(m, 0, 710);
	c.poll(m, right, 720);
	c.poll(m, 0, 730);
	check(m.current.resolution == 200, "the largest size");
	c.poll(m, right, 740);
	c.poll(m, 0, 750);
	check(m.current.resolution == 200, "Right stops at the largest size");
	check(c.poll(m, cross, 760) == effect::none && c.dropdown && c.option_focus == 4, "Cross opens the list on the size in use");
	c.poll(m, 0, 770);
	c.poll(m, up, 780);
	c.poll(m, 0, 790);
	check(c.option_focus == 3 && m.current.resolution == 200, "moving in the list changes nothing yet");
	check(c.poll(m, circle, 800) == effect::none && !c.dropdown && c.open && m.current.resolution == 200, "Circle leaves the list unchanged");
	c.poll(m, 0, 810);
	c.poll(m, cross, 820);
	c.poll(m, 0, 830);
	c.poll(m, down, 840);
	c.poll(m, 0, 850);
	check(c.option_focus == 0, "the list wraps");
	check(c.poll(m, cross, 860) == effect::close && !c.open && m.current.resolution == 50, "Confirm chooses and leaves Settings");
}

PBD_TEST(PbdSettingsMenu, StartCircleAndCloseLeaveTheMenu)
{
	auto m = sample_model();
	controller c;
	c.show(0);
	c.focus = at(row::resolution);
	// START in an open list closes the whole menu.
	c.poll(m, cross, 880);
	c.poll(m, 0, 890);
	check(c.dropdown, "the list is open");
	check(c.poll(m, start, 900) == effect::close && !c.open && !c.dropdown, "START closes the menu from an open list");

	// Close row and Circle.
	c.show(0);
	c.focus = at(row::close);
	check(c.poll(m, cross, 1000) == effect::close && !c.open, "Cross on Close closes");
	c.show(0);
	check(c.poll(m, circle, 1100) == effect::close, "Circle closes");
}

PBD_TEST(PbdSettingsMenu, ARowShowsTheChoiceInUse)
{
	auto m = sample_model();
	check(value_text(m, row::audio_output) == m.audio_outputs[0].label, "the default output");
	// Endpoint IDs compare without letter case: the launcher may save another case than Windows lists.
	m.current.audio_output = "{0.0.0.00000000}.{aaaaaaaa-2222-3333-4444-555555555555}";
	check(value_text(m, row::audio_output) == m.audio_outputs[2].label, "a device is found whatever its letter case");
	check(pending(m, row::audio_output), "a new device waits for the next session");
	m.current.audio_output = "{0.0.0.00000000}.{99999999-2222-3333-4444-555555555555}";
	check(chosen_index(m, m.current, row::audio_output) == m.audio_outputs.size(), "an unplugged device has no listed choice");
	m.current = m.start;
	m.current.resolution = 150;
	check(value_text(m, row::resolution) == "150%", "a size the launcher does not offer shows its percentage");
	check(value_text(m, row::display) == m.displays[0].label, "the window's monitor");
	check(when(row::display) == timing::next_session && when(row::window) == timing::on_close && when(row::close) == timing::none,
		"each row says when it applies");
	model none;
	check(options(none, row::display).empty(), "no monitor list");
	controller c;
	c.show(0);
	c.focus = at(row::display);
	check(c.poll(none, cross, 0) == effect::none && !c.dropdown, "a row without choices does not open a list");
}

PBD_TEST(PbdSettingsMenu, OnlyChangedSettingsAreWritten)
{
	using namespace pbd::json;
	auto m = sample_model();
	auto decoded = json_parser(changes_json(m)).parse();
	check(decoded.value);
	check(is(decoded.value->find("schema"), "pbd-game-settings-changes-1"));
	const auto* patch = decoded.value->find("patch");
	check(patch && patch->kind == json_kind::object && patch->fields.empty(), "nothing changed: an empty patch");
	m.current.volume = 55;
	m.current.resolution = 133;
	m.current.fullscreen = false;
	m.current.vsync = true;
	m.current.audio_output = "{0.0.0.00000000}.{11111111-2222-3333-4444-555555555555}";
	m.current.display = m.displays[1].id;
	decoded = json_parser(changes_json(m)).parse();
	check(decoded.value);
	check(is(decoded.value->find("schema"), "pbd-game-settings-changes-1"));
	patch = decoded.value->find("patch");
	check(patch);
	const auto* video = patch->find("video");
	const auto* audio = patch->find("audio");
	check(video && audio);
	std::uint32_t value = 0;
	bool flag = false;
	check(number32(video->find("resolutionScale"), 0, 200, value) && value == 133);
	check(is(video->find("windowMode"), "windowed"));
	check(boolean(video->find("vsync"), flag) && flag);
	check(is(video->find("gameDisplay"), m.current.display), "the display's backslashes survive JSON encoding");
	check(number32(audio->find("masterVolume"), 0, 100, value) && value == 55);
	check(is(audio->find("outputDevice"), m.current.audio_output));
	m.current = m.start;
	m.current.fullscreen = false;
	m.start.fullscreen = false;
	m.borderless = true;
	m.current.fullscreen = true;
	decoded = json_parser(changes_json(m)).parse();
	check(decoded.value);
	patch = decoded.value->find("patch");
	check(patch);
	video = patch->find("video");
	check(video && is(video->find("windowMode"), "borderless"), "fullscreen saves Borderless when the session drew borderless");
	m = sample_model();
	m.current.audio_output = "{0.0.0.00000000}.{aaaaaaaa-2222-3333-4444-555555555555}";
	m.start.audio_output = "{0.0.0.00000000}.{AAAAAAAA-2222-3333-4444-555555555555}";
	decoded = json_parser(changes_json(m)).parse();
	check(decoded.value);
	patch = decoded.value->find("patch");
	check(patch && !patch->find("audio"), "the same device in another case is no change");
	m.current.resolution = 150;
	decoded = json_parser(changes_json(m)).parse();
	check(decoded.value);
	patch = decoded.value->find("patch");
	check(patch && !patch->find("video"), "a size the launcher does not offer is never saved");
}

PBD_TEST(PbdSettingsMenu, ASettingBackAtItsStartIsStillWritten)
{
	auto m = sample_model();
	m.start.input.device = m.current.input.device = "first controller";
	const auto original = m.current;
	const auto holds = [&](std::string_view text)
	{
		return changes_json(m).find(text) != std::string::npos;
	};
	m.current.resolution = 67;
	m.current.volume = 40;
	m.current.input.mapping[0] = "2";
	m.current.input.device = "another controller";
	note_changes_sent(m);
	m.current = original;
	m.current.vsync = true;
	check(holds("\"resolutionScale\":100"), "the launcher saved 67 and has to hear of the way back");
	check(holds("\"masterVolume\":80") && holds("\"vsync\":true"));
	check(holds("\"square\":\"1\"") && holds("\"controllerLastUsed\":\"first controller\""));
	check(!holds("windowMode") && !holds("gameDisplay") && !holds("outputDevice") && !holds("triangle"), "never changed, never written");
	launcher_audio(m, 60, false, 1);
	check(!holds("masterVolume"), "the launcher's own volume is not sent back to it");
	m.current.input.device.clear();
	check(!holds("controllerLastUsed"), "the launcher refuses a file with an empty name");
}

PBD_TEST(PbdSettingsMenu, ThePointerOpensListsAndStepsTheVolume)
{
	auto m = sample_model();
	controller c;
	c.show(0);
	const auto centre = [](rect r)
	{
		return std::pair{r.x + r.w / 2.f, r.y + r.h / 2.f};
	};
	auto [vx, vy] = centre(row_rect(at(row::vsync)));
	check(c.pointer(m, vx, vy, false) == effect::none && c.focus == at(row::vsync) && !c.dropdown, "hovering a row focuses it");
	check(c.pointer(m, vx, vy, true) == effect::none && c.dropdown && c.option_focus == 1, "a click opens its list on the value in use");
	const float top = stack_top(m, row::vsync, 2);
	auto [ox, oy] = centre(option_rect(top, 0));
	check(c.pointer(m, ox, oy, false) == effect::none && c.option_focus == 0 && !m.current.vsync, "hovering an option highlights it");
	check(c.pointer(m, ox, oy, true) == effect::close && !c.open && m.current.vsync, "a click confirms and leaves Settings");
	c.show(0);
	c.pointer(m, vx, vy, true);
	check(c.dropdown, "the list is open again");
	check(c.pointer(m, 100.f, 100.f, true) == effect::none && !c.dropdown && m.current.vsync, "a click outside closes the list unchanged");
	auto [volume_x, volume_y] = centre(row_rect(at(row::volume)));
	c.pointer(m, volume_x, volume_y, false);
	auto [rx, ry] = centre(stepper_rect(true));
	check(c.pointer(m, rx, ry, true) == effect::volume && m.current.volume == 85, "the > beside the focused volume raises it");
	auto [lx, ly] = centre(stepper_rect(false));
	check(c.pointer(m, lx, ly, true) == effect::volume && m.current.volume == 80, "the < lowers it");
	check(c.pointer(m, volume_x - 300.f, volume_y, true) == effect::none && !c.dropdown, "a click on the Volume row itself opens nothing");
	auto [cx, cy] = centre(row_rect(at(row::close)));
	check(c.pointer(m, cx, cy, true) == effect::close && !c.open, "a click on Close closes");
	c.show(0);
	check(c.focus == at(row::close), "reopening keeps the last focused row");
	c.focus = 0;
	check(c.wheel(m, false) == effect::none && c.focus == 1, "the wheel moves the focus");
	check(c.back(m) == effect::close && !c.open, "a right click goes back out of the menu");
	check(row_top(at(row::close)) - row_top(at(row::controls)) == row_pitch + close_gap, "Close sits apart from the settings");
}

PBD_TEST(PbdSettingsMenu, TheViewCarriesEachRowAndItsControls)
{
	auto m = sample_model();
	controller c;
	c.show(0);
	auto v = make_view(m, c, run_kind::practice);
	check(v.open && v.run == run_kind::practice && v.rows[at(row::volume)].value == "80" && v.rows[at(row::volume)].when == timing::now,
		"the view carries the rows");
	check(v.prompts.size() == 3 && v.prompts[0].keys == "{dpad:lr}", "Volume's control bar");
	c.focus = at(row::audio_output);
	m.current.audio_output = m.audio_outputs[1].id;
	v = make_view(m, c, run_kind::replay);
	check(v.rows[at(row::audio_output)].pending && v.prompts[0].keys == "{cross}" && v.help == row_help(row::audio_output),
		"a pending device, its help and its control bar");
	c.press(m, cross);
	v = make_view(m, c, run_kind::replay);
	check(v.dropdown && v.options.size() == 3 && v.option_current == 1, "an open list");
	c.dropdown = false;
	c.focus = at(row::controls);
	v = make_view(m, c, run_kind::practice);
	check(v.prompts.size() == 3 && v.prompts[0].keys == "{cross}" && v.prompts[0].label == "Open");
	c.focus = at(row::close);
	v = make_view(m, c, run_kind::spectating);
	check(v.prompts.size() == 3 && v.rows[at(row::close)].value.empty(), "Close's control bar");
}

// Where the update latch injects the ports' words, the claim blanks only Practice's own controller: a replay's recorded
// fighters and a watcher's two ports keep the recorded input while the menu is open (the watcher's ports are checked
// against the source's applied words every frame, so a blanked frame would fault the watch).
PBD_TEST(PbdSettingsMenu, OnlyPracticesPortsReadNeutralUnderTheMenu)
{
	for (std::uint32_t port = 0; port < 2; ++port)
	{
		check(!blanks_port(false, true, port, false) && !blanks_port(false, true, port, true), "no claim blanks nothing");
		check(!blanks_port(true, false, port, false) && !blanks_port(true, false, port, true), "a replay's or a watcher's ports keep the recorded input");
		check(blanks_port(true, true, port, false), "Practice's ports read neutral while claimed");
	}
	check(blanks_port(true, true, 0, true) && !blanks_port(true, true, 1, true), "the dummy's playback keeps feeding P2 while it plays");
}

PBD_TEST(PbdSettingsMenu, ChangesGoToTheNamedFileOrBesideTheStopFile)
{
	pbd::test::test_switches switches;
	const std::filesystem::path run = "run";
	switches.set({{"PBD_GAME_SETTINGS_CHANGES", "run/named.json"}, {"PBD_STOP_FILE", "set/STOP.flag"}, {"PBD_TICK_PROBE_OUTPUT", "records"}});
	check(changes_path() == run / "named.json", "the launcher's own file comes first");
	switches.set({{"PBD_GAME_SETTINGS_CHANGES", std::nullopt}, {"PBD_STOP_FILE", "run/STOP.flag"}});
	check(changes_path() == run / "game-settings-changes.json", "an online set's launcher reads them beside the stop file, wherever records go");
	switches.set({{"PBD_STOP_FILE", std::nullopt}, {"PBD_TICK_PROBE_OUTPUT", std::nullopt}});
	check(!changes_path(), "without either there is no place for them");
}

// The game window lets only the launcher's own process take the foreground: a malformed PBD_LAUNCHER_PID names nobody, and
// in particular never 0xFFFFFFFF (ASFW_ANY, every process).
PBD_TEST(PbdSettingsMenu, OnlyAPlainProcessIdNamesTheLauncher)
{
	check(parse_launcher_process_id("13584") == std::optional<std::uint32_t>(13584u), "a decimal process ID is read");
	check(parse_launcher_process_id("4294967294") == std::optional<std::uint32_t>(4294967294u), "the largest process ID is read");
	check(!parse_launcher_process_id("4294967295"), "ASFW_ANY is never a launcher");
	check(!parse_launcher_process_id("4294967296") && !parse_launcher_process_id("99999999999"), "beyond 32 bits names nobody");
	check(!parse_launcher_process_id("") && !parse_launcher_process_id("0"), "no ID or zero names nobody");
	check(!parse_launcher_process_id("-1") && !parse_launcher_process_id("+4") && !parse_launcher_process_id(" 4") &&
			  !parse_launcher_process_id("4 ") && !parse_launcher_process_id("0x10") && !parse_launcher_process_id("12a"),
		"only plain decimal digits");
}

PBD_TEST(PbdSettingsMenu, TheHudViewIsSavedOnceChangedEvenBackAtItsStart)
{
	auto m = sample_model();
	// Nothing changed in this run: no watchView in the file.
	check(changes_json(m).find("watchView") == std::string::npos);
	// A press, with the menu never opened: the session's values stay as they started and only the view is new.
	check(note_watch_view(m, "clean") && !note_watch_view(m, "clean"));
	const auto text = changes_json(m);
	check(text.find("\"game\":{\"watchView\":\"clean\"}") != std::string::npos);
	const auto decoded = pbd::json::json_parser(text).parse();
	check(decoded.value);
	const auto* patch = decoded.value->find("patch");
	check(patch && patch->find("game") && pbd::json::is(patch->find("game")->find("watchView"), "clean"));
	check(!patch->find("video") && !patch->find("audio") && !patch->find("controls"));
	// The Challenge list choice and the view share one game object.
	m.current.online_strip = "hide";
	check(changes_json(m).find("\"game\":{\"practiceOnlineStrip\":\"hide\",\"watchView\":\"clean\"}") != std::string::npos);
	// Full, then four presses back to Full: the launcher merged each step, so the file says full.
	namespace hud = pbd::watch_view;
	hud::state s;
	auto fresh = sample_model();
	for (int press = 0; press < 4; ++press)
	{
		hud::cycle(s);
		note_watch_view(fresh, hud::name(hud::current(s)));
	}
	check(hud::current(s) == hud::view::full && hud::changed(s));
	check(changes_json(fresh).find("\"game\":{\"watchView\":\"full\"}") != std::string::npos);
}
