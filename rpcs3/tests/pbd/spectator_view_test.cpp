#include "spectator_channel_fixture.h"

#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"
#include "Emu/PBD/core/match/pbd_spectator_mouse.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace watch_fixture;

PBD_TEST(PbdSpectatorChannel, TableSlotsTravelBesideTheWatchedButtons)
{
	auto binding = identity(true);
	binding.custom_fields = true;
	sample_document f(true, binding);
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0, 2, false, 0x40, {3, 10});
	check(f.input.poll_input(test_hash));
	const auto frame = f.input.reserve();
	check(frame && frame->look_slots == std::array<u32, 2>{3, 10});
	check(frame->pads == std::array<std::uint16_t, 2>{0x40, 0x20});
}

PBD_TEST(PbdSpectatorChannel, BroadcastControlsFollowTheCurrentWatchGeneration)
{
	presentation shown;
	shown.mode = view_mode::broadcast;
	publish_presentation(901, shown);
	check(broadcast_active(901));
	check(!broadcast_active(0) && !broadcast_active(902));
	shown.active = false;
	publish_presentation(901, shown);
	check(!broadcast_active(901));
	shown.active = true;
	shown.mode = view_mode::watch;
	publish_presentation(902, shown);
	check(!broadcast_active(901) && !broadcast_active(902));
}

PBD_TEST(PbdSpectatorChannel, AdoptedWatchOwnsTheHudOnlyForItsNativeGeneration)
{
	check(!active(903) && !load_presentation(903).active);
	presentation shown;
	publish_presentation(903, shown);
	check(active(903) && load_presentation(903).hidden);
	shown.hidden = false;
	publish_presentation(903, shown);
	check(active(903) && !load_presentation(903).hidden);
	check(!active(904) && !load_presentation(904).active && !active(0));
	shown.active = false;
	publish_presentation(903, shown);
	check(!active(903) && !load_presentation(903).active);
}

PBD_TEST(PbdSpectatorChannel, StandbyPresentationCanEnterAndLeaveBroadcast)
{
	sample_document f(true);
	f.prepare();
	check(!broadcast_active(9));
	const std::string fields = R"(,"hidden":false,"catchUp":false,"leftName":"Left","rightName":"Right","score":{"left":0,"right":0},"delayFrames":180)";
	f.control(R"("type":"presentation","mode":"broadcast")" + fields);
	check(broadcast_active(9));
	check(!broadcast_active(10));
	f.control(R"("type":"presentation","mode":"watch")" + fields);
	check(!broadcast_active(9));
	f.control(R"("type":"presentation","mode":"broadcast")" + fields);
	check(broadcast_active(9));
}

PBD_TEST(PbdSpectatorChannel, WhatCannotBeShownIsLeftOutAndTheWatchGoesOn)
{
	namespace ui = pbd::spectator_ui;
	sample_document f;
	f.prepare();
	f.begin();
	const std::string shown = R"("type":"presentation","hidden":false,"catchUp":false,"mode":"watch","delayFrames":180)";
	f.control(shown + R"(,"leftName":"Koi","rightName":"Rook","score":{"left":1,"right":0})");
	check(!f.input.take_left_out());
	// A line with a control character is dropped; the others of the same update show.
	f.control(
		R"("type":"chat","visible":true,"additions":[{"messageId":"a","text":"one\u0007"},{"messageId":"b","authorName":"Rook","text":"two"},{"messageId":"c"}])");
	check(f.input.healthy() && pbd::corner_chat::load().count == 1 && pbd::corner_chat::load().lines[0].text == "Rook: two");
	check(std::string_view(f.input.take_left_out()) == "chat line");
	f.control(R"("type":"chat","visible":true)");
	f.control(R"("type":"watch_ui","revision":1,"bar":true,"firstTo":2,"unread":0,"chat":{"lines":[{"text":"a\nb"},{"text":"gg"}]})");
	check(f.input.healthy() && ui::load(9).chat && ui::load(9).chat->lines.size() == 1);
	// The same for a turn, a notice, a chat tab and the name the chat goes to.
	f.control(
		R"("type":"watch_ui","revision":2,"bar":true,"firstTo":2,"unread":0,"turn":{"id":"t"},"notice":{"id":"n","text":"\u0007"},"chat":{"tabs":[""],"to":"a\nb"})");
	check(f.input.healthy() && ui::load(9).chat && ui::load(9).chat->tabs.empty() && !ui::load(9).turn && !ui::load(9).notice);
	// A name that cannot be shown is empty, of one that is too long the start shows, and a score that cannot be read leaves
	// the last one up.
	f.control(shown + R"(,"leftName":"Ko\u0007i","rightName":"a name longer than any","score":{"left":2,"right":11})");
	check(f.input.healthy() && f.input.display().left_name.empty() && f.input.display().right_name == "a name longer th");
	check(f.input.display().left_score == 1 && f.input.display().right_score == 0);
	// The session hears of the first one only.
	check(!f.input.take_left_out());
	// What steers the watch is still refused.
	f.control(
		R"("type":"presentation","hidden":false,"mode":"watch","delayFrames":180,"leftName":"Koi","rightName":"Rook","score":{"left":1,"right":0})", false);
	check(!f.input.healthy() && f.input.reason() == "presentation_invalid");
	pbd::corner_chat::clear();
}

PBD_TEST(PbdSpectatorChannel, InitialResourceLoadingStaysHidden)
{
	auto m = identity();
	m.direct_start = true;
	sample_document f(false, m);
	f.prepare();
	f.begin();
	check(load_presentation(9).hidden);
}

PBD_TEST(PbdSpectatorChannel, WatchScreenAndGameVisibility)
{
	{
		// The watcher's screen: watch_ui sends the whole screen, the watched game's phase decides when it shows, and the watcher's
		// presses become spectator-pad-N.json files with their own serial.
		namespace ui = pbd::spectator_ui;
		sample_document f(true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{"
				  "\"left\":1,\"right\":0},\"delayFrames\":180");
		f.control("\"type\":\"watch_ui\",\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":2,\"preview\":{\"id\":\"m1\",\"author\":\"Velvet\",\"text\":"
				  "\"close one\"}");
		check(f.input.screen() && f.input.screen()->unread == 2 && f.input.screen()->first_to == 2);
		const auto first = ui::load(9);
		check(first.present && !first.shown && first.bar && first.game == 1 && first.left_name == "Koi" && first.left_score == 1);
		// The preview waits to show: its fade starts when the screen first shows it, not while the cover is up.
		check(first.new_line && first.new_line->id == "m1" && !first.new_line_since_ms);
		// Before the intro nothing shows, whatever the phase, and only Circle reports.
		f.input.observe_phase(17, 5);
		check(!ui::load(9).shown);
		f.input.read_pad(0);
		f.input.read_pad(pbd::pad_bits::square | pbd::pad_bits::circle);
		check(f.input.pad_events() == 1);
		// Exposed, the screen shows in a fight and hides when the pending phase cannot be read.
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		check(ui::load(9).shown);
		const auto since = ui::load(9).new_line_since_ms;
		check(since);
		f.input.observe_phase(17, std::nullopt);
		check(!ui::load(9).shown);
		f.input.observe_phase(17, 5);
		check(ui::load(9).shown && ui::load(9).new_line_since_ms == since);
		f.input.read_pad(0);
		f.input.read_pad(pbd::pad_bits::square);
		check(f.input.pad_events() == 2);
		// The in-game menu (Esc) holds the controller: the screen gives way to it, and its Circle (back, close) writes no pad event,
		// so it never also stops the watch; Circle still down when the menu lets go is no press, and the screen shows again.
		f.input.read_pad(0, true);
		check(!ui::load(9).shown);
		f.input.read_pad(pbd::pad_bits::square | pbd::pad_bits::r2, true);
		f.input.read_pad(pbd::pad_bits::circle, true);
		check(f.input.pad_events() == 2 && !ui::load(9).shown);
		f.input.read_pad(pbd::pad_bits::circle);
		check(f.input.pad_events() == 2 && ui::load(9).shown && ui::load(9).new_line_since_ms == since);
		const auto pad_file = [&](u64 serial)
		{
			std::ifstream in(f.directory / ("spectator-pad-" + std::to_string(serial) + ".json"), std::ios::binary);
			check(in);
			auto parsed = json_parser(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())).parse();
			check(parsed.value);
			return std::move(*parsed.value);
		};
		const auto circle = pad_file(1), square = pad_file(2);
		std::uint32_t number = 0;
		bool flag = false;
		check(is(circle.find("schema"), "pbd-spectator-pad-1") && number32(circle.find("serial"), 1, 1, number) &&
			  is(circle.find("button"), "circle") && pbd::json::boolean(circle.find("shown"), flag) && !flag &&
			  number32(circle.find("uiRevision"), 1, 1, number));
		check(is(square.find("button"), "square") && pbd::json::boolean(square.find("shown"), flag) && flag &&
			  pbd::json::boolean(square.find("chatOpen"), flag) && !flag);
		// The chat opens: the same preview keeps its time; the directions and Cross report nothing, and R1 reports with the chat
		// open and the revision it was pressed on.
		f.control("\"type\":\"watch_ui\",\"revision\":2,\"bar\":true,\"firstTo\":2,\"unread\":0,\"preview\":{\"id\":\"m1\",\"author\":\"Velvet\",\"text\":"
				  "\"close one\"},"
				  "\"chat\":{}");
		check(ui::load(9).new_line_since_ms == since && ui::load(9).chat);
		f.input.read_pad(0);
		f.input.read_pad(pbd::pad_bits::right | pbd::pad_bits::cross);
		check(f.input.pad_events() == 2);
		f.input.read_pad(0);
		f.input.read_pad(pbd::pad_bits::r1);
		const auto tab = pad_file(3);
		check(f.input.pad_events() == 3 && is(tab.find("button"), "r1") && pbd::json::boolean(tab.find("chatOpen"), flag) && flag &&
			  number32(tab.find("uiRevision"), 2, 2, number));
		// A revision that does not grow refuses like any invalid control.
		f.control("\"type\":\"watch_ui\",\"revision\":2,\"bar\":true,\"firstTo\":2,\"unread\":0", false);
		check(f.input.reason() == "watch_ui_invalid" && !ui::load(9).shown);
	}
}

PBD_TEST(PbdSpectatorChannel, OpenChatStaysVisibleBetweenRounds)
{
	namespace ui = pbd::spectator_ui;
	sample_document f(true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":"
			  "0,\"right\":0},\"delayFrames\":180");
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	f.control("\"type\":\"watch_ui\",\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0");
	f.input.observe_phase(17, 4);
	check(!ui::load(9).shown);
	f.input.observe_phase(17, 5);
	check(ui::load(9).shown);
	f.control("\"type\":\"watch_ui\",\"revision\":2,\"bar\":true,\"firstTo\":2,\"unread\":0,"
			  "\"chat\":{\"tabs\":[\"Lobby\"],\"tab\":0,\"lines\":[{\"author\":\"Koi\",\"text\":\"gg\"}]}");
	const auto open = ui::load(9);
	check(open.shown && open.chat && open.chat->lines.size() == 1);
	for (const u32 phase : {6u, 7u, 8u, 9u, 10u, 11u, 12u, 37u})
	{
		f.input.observe_phase(17, phase);
		const auto round_end = ui::load(9);
		check(round_end.shown && round_end.chat == open.chat, "open chat during round end phase " + std::to_string(phase));
	}
	f.input.observe_phase(16, 0);
	check(ui::load(9).shown && ui::load(9).chat == open.chat);
	f.input.observe_phase(16, 5);
	check(ui::load(9).shown && ui::load(9).chat == open.chat);
	f.input.observe_phase(3, 0);
	check(!ui::load(9).shown);
	f.play(1);
	f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
	check(f.finish(2) && !ui::load(9).shown);
	f.begin(2, 2, nullptr, true, "");
	f.packet(2, 2, 0, 2);
	check(f.input.poll_input(test_hash));
	f.play(2, true, {5, 40, 41});
	f.input.observe_phase(17, 4);
	check(!ui::load(9).shown);
	f.input.observe_phase(17, 5);
	check(ui::load(9).shown);
}

PBD_TEST(PbdSpectatorChannel, ClicksOnTheWatcherScreenPressTheirButtons)
{
	// A click on a drawn control is the press its button makes: one press per click with a release read between, a tab reached
	// with L1/R1 presses, and nothing while the in-game menu holds the controller or once the screen has no controls.
	namespace ui = pbd::spectator_ui;
	namespace mouse = pbd::spectator::mouse;
	check(ui::prompt_button("{circle}") == pbd::pad_bits::circle && ui::prompt_button("{start}") == pbd::pad_bits::start);
	check(ui::prompt_button("{l1}/{r1}") == pbd::pad_bits::r1 && ui::prompt_button("Chat") == 0 && ui::prompt_button("{up}") == 0);
	sample_document f(true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":"
			  "0,\"right\":0},\"delayFrames\":180");
	f.control("\"type\":\"watch_ui\",\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0");
	f.input.observe_phase(17, 5);
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	check(ui::load(9).shown);
	f.input.read_pad(0);
	const auto pressed = [&](u64 serial, std::string_view button)
	{
		std::ifstream in(f.directory / ("spectator-pad-" + std::to_string(serial) + ".json"), std::ios::binary);
		check(in);
		auto parsed = json_parser(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())).parse();
		check(parsed.value);
		return is(parsed.value->find("button"), button);
	};
	mouse::layout bar;
	bar.add({56.f, 677.f, 120.f, 32.f, mouse::kind::button, pbd::pad_bits::square});
	mouse::publish(bar);
	// The viewport is 1920x1080 at (0, 0): canvas (100, 693) is window (150, 1039.5).
	check(!mouse::pointer(150.f, 900.f, 1920.f, 1080.f, true) && mouse::active());
	check(mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true) && mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true));
	for (int read = 0; read < 4; ++read)
		f.input.read_pad(0);
	check(f.input.pad_events() == 2 && pressed(1, "square") && pressed(2, "square"));
	// The chat open on its first tab: a click on the third tab is two R1 presses; a click beside the controls is nothing.
	f.control("\"type\":\"watch_ui\",\"revision\":2,\"bar\":true,\"firstTo\":2,\"unread\":0,"
			  "\"chat\":{\"tabs\":[\"All\",\"Lobby\",\"Direct\"],\"tab\":0}");
	mouse::layout chat;
	chat.chat = true;
	chat.add({100.f, 198.f, 60.f, 34.f, mouse::kind::tab, 2});
	mouse::publish(chat);
	check(mouse::pointer(195.f, 320.f, 1920.f, 1080.f, true) && !mouse::pointer(360.f, 816.f, 1920.f, 1080.f, true));
	for (int read = 0; read < 6; ++read)
		f.input.read_pad(0);
	check(f.input.pad_events() == 4 && pressed(3, "r1") && pressed(4, "r1"));
	// While the in-game menu holds the controller a click presses nothing, then or after.
	check(mouse::pointer(195.f, 320.f, 1920.f, 1080.f, true));
	f.input.read_pad(0, true);
	f.input.read_pad(0);
	f.input.read_pad(0);
	check(f.input.pad_events() == 4);
	// Circle ends the chat, then stops watching: a second click on End Chat is dropped once the chat has closed.
	mouse::layout end_chat;
	end_chat.chat = true;
	end_chat.add({56.f, 677.f, 120.f, 32.f, mouse::kind::button, pbd::pad_bits::circle});
	mouse::publish(end_chat);
	check(mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true) && mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true));
	f.input.read_pad(0);
	check(f.input.pad_events() == 5 && pressed(5, "circle"));
	f.control("\"type\":\"watch_ui\",\"revision\":3,\"bar\":true,\"firstTo\":2,\"unread\":0");
	for (int read = 0; read < 4; ++read)
		f.input.read_pad(0);
	check(f.input.pad_events() == 5, "a click on End Chat stopped the watch");
	mouse::publish(chat);
	// A screen without controls drops the clicks not yet read.
	check(mouse::pointer(195.f, 320.f, 1920.f, 1080.f, true));
	mouse::publish({});
	check(!mouse::active() && !mouse::pointer(195.f, 320.f, 1920.f, 1080.f, true));
	f.input.read_pad(0);
	f.input.read_pad(0);
	check(f.input.pad_events() == 5);
}

PBD_TEST(PbdSpectatorChannel, TheScoreStripShowsThroughBroadcastsAndBetweenFights)
{
	// The tournament score strip over the life bars shows while the launcher asks for it for a set with a length, the cover is
	// down and the watch is healthy, including in broadcasts and outside battle scenes.
	namespace ui = pbd::spectator_ui;
	sample_document f(true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	const auto present = [&](bool hidden, std::string_view mode)
	{
		const std::string fields = ",\"catchUp\":false,\"mode\":\"" + std::string(mode) +
		                           "\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":2,\"right\":1},\"delayFrames\":180";
		f.control("\"type\":\"presentation\",\"hidden\":" + std::string(hidden ? "true" : "false") + fields);
	};
	const auto send_ui = [&](u64 revision, u32 first_to, bool strip, bool valid = true)
	{
		const std::string counts = ",\"bar\":true,\"firstTo\":" + std::to_string(first_to) + ",\"unread\":0,\"scoreStrip\":" + (strip ? "true" : "false");
		f.control("\"type\":\"watch_ui\",\"revision\":" + std::to_string(revision) + counts, valid);
	};
	present(false, "broadcast");
	send_ui(1, 3, true);
	// The cover stays up until the first intro is read back.
	check(ui::load(9).present && !ui::load(9).strip);
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	const auto aired = ui::load(9);
	check(aired.strip && !aired.shown && aired.first_to == 3 && aired.left_score == 2 && aired.right_score == 1 && aired.left_name == "Koi" &&
		  aired.right_name == "Rook");
	// A fight on screen and a K.O. change nothing.
	f.input.observe_phase(17, 5);
	check(ui::load(9).strip && !ui::load(9).shown);
	f.input.observe_phase(17, 6);
	check(ui::load(9).strip && !ui::load(9).shown);
	f.input.observe_phase(3, 0);
	// The cover hides it; uncovered outside a battle, it shows again without the watcher's screen.
	present(true, "watch");
	check(!ui::load(9).strip);
	present(false, "watch");
	check(ui::load(9).strip && !ui::load(9).shown);
	// The launcher turns it off, or sends no set length; then on again.
	send_ui(2, 3, false);
	check(!ui::load(9).strip);
	send_ui(3, 0, true);
	check(!ui::load(9).strip);
	send_ui(4, 3, true);
	check(ui::load(9).strip);
	// A failed watch draws none.
	send_ui(4, 3, true, false);
	check(!f.input.healthy() && !ui::load(9).strip);
}

PBD_TEST(PbdSpectatorChannel, TheWatchersTurnShowsWheneverTheWatchIsHealthy)
{
	// A healthy watch shows the player's turn over the cover, in a fight and in a broadcast. The preview gives way to it.
	// Cross names the turn wherever it appears. Start can still report outside the watcher's screen.
	namespace ui = pbd::spectator_ui;
	sample_document f(true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	const auto present = [&](bool hidden, std::string_view mode)
	{
		const std::string fields = ",\"catchUp\":false,\"mode\":\"" + std::string(mode) +
		                           "\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":1,\"right\":1},\"delayFrames\":180";
		f.control("\"type\":\"presentation\",\"hidden\":" + std::string(hidden ? "true" : "false") + fields);
	};
	const std::string preview = ",\"preview\":{\"id\":\"m1\",\"author\":\"Velvet\",\"text\":\"close one\"}";
	const std::string turn = ",\"turn\":{\"id\":\"turn:9:pair-1\",\"text\":\"9 s \xC2\xB7 Join Battle. The set is over.\"}";
	const auto send_ui = [&](u64 revision, const std::string& fields, bool valid = true)
	{
		f.control("\"type\":\"watch_ui\",\"revision\":" + std::to_string(revision) + ",\"bar\":true,\"firstTo\":2,\"unread\":0" + fields, valid);
	};
	// One press: a release read, then the buttons down.
	const auto press = [&](std::uint16_t buttons)
	{
		f.input.read_pad(0);
		f.input.read_pad(buttons);
	};
	const auto pad_file = [&](u64 serial)
	{
		std::ifstream in(f.directory / ("spectator-pad-" + std::to_string(serial) + ".json"), std::ios::binary);
		check(in);
		auto parsed = json_parser(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())).parse();
		check(parsed.value);
		return std::move(*parsed.value);
	};
	present(false, "watch");
	namespace mouse = pbd::spectator::mouse;
	mouse::layout skip;
	skip.add({56.f, 677.f, 120.f, 32.f, mouse::kind::button, pbd::pad_bits::start});
	mouse::publish(skip);
	check(mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true));
	send_ui(1, turn + preview);
	f.input.read_pad(0);
	mouse::publish({});
	check(!f.input.pad_events(), "a pending skip answered the new turn");
	// The cover stays up until the first intro is read back. Cross still names the turn.
	check(load_presentation(9).hidden && ui::load(9).present && ui::load(9).turn && !ui::load(9).shown && !ui::load(9).new_line);
	press(pbd::pad_bits::cross);
	const auto covered = pad_file(1);
	check(f.input.pad_events() == 1 && is(covered.find("button"), "cross") && is(covered.find("turn"), "turn:9:pair-1"));
	// Exposed, before any fight: the turn shows without the watcher's screen, and the preview waits.
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	const auto intro = ui::load(9);
	check(intro.turn && intro.turn->id == "turn:9:pair-1" && intro.turn->text == "9 s \xC2\xB7 Join Battle. The set is over." && !intro.shown &&
		  !intro.new_line);
	// Outside the screen Start reports and names the turn. The panel shortcuts stay silent.
	press(pbd::pad_bits::start | pbd::pad_bits::square | pbd::pad_bits::r2 | pbd::pad_bits::triangle | pbd::pad_bits::l1 | pbd::pad_bits::r1);
	const auto outside = pad_file(2);
	bool flag = true;
	check(f.input.pad_events() == 2 && is(outside.find("button"), "start") && is(outside.find("turn"), "turn:9:pair-1") &&
		  pbd::json::boolean(outside.find("shown"), flag) && !flag);
	// In a fight the watcher's screen shows with the turn, still without the preview; its presses name the turn. Both stay at
	// a K.O.
	f.input.observe_phase(17, 5);
	check(ui::load(9).shown && ui::load(9).turn && !ui::load(9).new_line);
	const auto fight_bar = ui::bar_items(ui::load(9));
	check(fight_bar.size() == 3 && fight_bar[0].keys == "{circle}" && fight_bar[1].keys == "{square}" && fight_bar[2].keys == "{dpad:u}");
	// Square opens chat and owns the sample, even with a simultaneous Cross.
	press(pbd::pad_bits::square | pbd::pad_bits::cross);
	const auto fight = pad_file(3);
	check(f.input.pad_events() == 3 && is(fight.find("button"), "square") && is(fight.find("turn"), "turn:9:pair-1"));
	f.input.observe_phase(17, 6);
	check(ui::load(9).turn && ui::load(9).shown);
	// A broadcast keeps the turn, and Square is hidden so Cross names it.
	present(false, "broadcast");
	check(ui::load(9).turn && !ui::load(9).shown);
	press(pbd::pad_bits::cross | pbd::pad_bits::square);
	const auto aired = pad_file(4);
	check(f.input.pad_events() == 4 && is(aired.find("button"), "cross") && is(aired.find("turn"), "turn:9:pair-1"));
	// The launcher's cover keeps it, and a press under the cover names it; uncovered, it stays.
	present(true, "watch");
	check(load_presentation(9).hidden && ui::load(9).turn && !ui::load(9).shown);
	press(pbd::pad_bits::cross);
	const auto held = pad_file(5);
	check(f.input.pad_events() == 5 && is(held.find("button"), "cross") && is(held.find("turn"), "turn:9:pair-1"));
	present(false, "watch");
	check(ui::load(9).turn);
	// A watch_ui without it ends it. The preview then shows in the fight, its time starting only now: the clock is let pass a
	// millisecond first, so a time started under the turn would read earlier than `before`.
	f.input.observe_phase(17, 5);
	check(ui::load(9).turn && !ui::load(9).new_line);
	const u64 before = pbd::steady_ms();
	while (pbd::steady_ms() == before)
	{
	}
	send_ui(2, preview);
	const auto after = ui::load(9);
	check(!after.turn && after.shown && after.new_line && after.new_line->id == "m1" && after.new_line_since_ms > before);
	press(pbd::pad_bits::cross);
	check(f.input.pad_events() == 5);
	press(pbd::pad_bits::start);
	check(f.input.pad_events() == 6 && !pad_file(6).find("turn"));
	// Between games the turn stays over the cover and Cross still names it.
	send_ui(3, turn);
	check(ui::load(9).turn);
	f.play(1);
	f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
	check(f.finish(2));
	check(load_presentation(9).hidden && ui::load(9).turn && !ui::load(9).shown);
	press(pbd::pad_bits::cross);
	const auto between = pad_file(7);
	check(f.input.pad_events() == 7 && is(between.find("button"), "cross") && is(between.find("turn"), "turn:9:pair-1"));
	// A failed watch draws none.
	send_ui(3, turn, false);
	check(!f.input.healthy() && !ui::load(9).turn);
}

PBD_TEST(PbdSpectatorChannel, RecordedRankProfilesFollowTheWatchedCharacter)
{
	sample_document f;
	f.prepare();
	f.begin(
		1, 0, nullptr, true, fixed_picks + R"("rankProfiles":{"left":{"ranks":[{"rows":[12,13],"rank":19},{"rows":[7,8],"rank":34}]},"right":{"rank":10}},)");
	check(f.input.player_ranks({13, 32}) == std::array<u32, 2>{19, 10});
	check(f.input.player_ranks({8, 12}) == std::array<u32, 2>{34, 10});
	check(f.input.player_ranks({32, 12}) == std::array<u32, 2>{0, 10});
	sample_document legacy;
	legacy.prepare();
	legacy.begin();
	check(legacy.input.player_ranks({12, 32}) == std::array<u32, 2>{0, 0});
}

PBD_TEST(PbdSpectatorChannel, TheHudButtonChangesTheViewHereAndIsNeverReported)
{
	// D-pad Up changes the watcher's view in this game: no pad event file and nothing for the watched game. Under the cover, in a
	// broadcast and while the in-game menu holds the controller it does nothing, and so does the stick's Up. With the controls
	// hidden a click on the picture brings them back, but not the click that only brought the window forward.
	namespace mouse = pbd::spectator::mouse;
	namespace hud = pbd::watch_view;
	sample_document f(true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	const auto present = [&](std::string_view mode)
	{
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"" + std::string(mode) +
				  "\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":0,\"right\":0},\"delayFrames\":180");
	};
	const auto press = [&](std::uint16_t word, bool dpad, bool menu = false)
	{
		f.input.read_pad(0, menu);
		f.input.read_pad(word, menu, dpad);
	};
	present("watch");
	f.control("\"type\":\"watch_ui\",\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0");
	const auto before = hud::revision();
	// The cover is up until the first intro is read back.
	press(pbd::pad_bits::up, true);
	check(hud::revision() == before && f.input.pad_events() == 0);
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	check(!load_presentation(9).hidden);
	// Before the first fight, the game on screen: one view on, no file.
	const auto from = hud::current();
	press(pbd::pad_bits::up, true);
	check(hud::revision() == before + 1 && hud::current() == hud::next(from) && f.input.pad_events() == 0);
	press(pbd::pad_bits::up, false);
	press(pbd::pad_bits::up, true, true);
	f.input.read_pad(0);
	check(hud::revision() == before + 1 && f.input.pad_events() == 0);
	// A click on the bar's HUD is the button, but not the press that only brought the window forward.
	mouse::layout bar;
	bar.add({56.f, 677.f, 120.f, 32.f, mouse::kind::view, pbd::pad_bits::up});
	mouse::publish(bar);
	check(mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true, 0.f, 0.f, true));
	for (int read = 0; read < 3; ++read)
		f.input.read_pad(0);
	check(hud::revision() == before + 1 && f.input.pad_events() == 0);
	check(mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true));
	for (int read = 0; read < 3; ++read)
		f.input.read_pad(0);
	check(hud::revision() == before + 2 && f.input.pad_events() == 0);
	// The controls hidden: the picture is a target, not a control.
	while (hud::current() != hud::view::clean)
		hud::cycle();
	const auto hidden = hud::revision();
	// A chat preview that arrives meanwhile keeps its time for when it can be seen.
	f.input.observe_phase(17, 5);
	f.control("\"type\":\"watch_ui\",\"revision\":2,\"bar\":true,\"firstTo\":2,\"unread\":1,\"preview\":{\"id\":\"m1\",\"author\":\"Velvet\","
			  "\"text\":\"close one\"}");
	f.input.read_pad(0);
	check(pbd::spectator_ui::load(9).shown && pbd::spectator_ui::load(9).new_line && !pbd::spectator_ui::load(9).new_line_since_ms);
	mouse::layout picture;
	picture.picture = true;
	mouse::publish(picture);
	check(mouse::active());
	check(!mouse::pointer(960.f, 400.f, 1920.f, 1080.f, true, 0.f, 0.f, true));
	f.input.read_pad(0);
	check(hud::revision() == hidden && hud::current() == hud::view::clean);
	check(!mouse::pointer(960.f, 400.f, 1920.f, 1080.f, true));
	f.input.read_pad(0);
	check(hud::revision() == hidden + 1 && hud::current() == hud::view::full && f.input.pad_events() == 0);
	check(pbd::spectator_ui::load(9).new_line_since_ms);
	mouse::publish({});
	// A broadcast shapes its own screen: Up does nothing there.
	present("broadcast");
	const auto aired = hud::revision();
	press(pbd::pad_bits::up, true);
	check(hud::revision() == aired && f.input.pad_events() == 0);
}
