#include "local_fight_fixture.h"
#include "failing_allocations.h"
#include "peer_match_fixture.h"
#include "select_tables_fixture.h"
#include "test_switches.h"
#include "Emu/PBD/emulator/display/pbd_overlay_controls.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_presentation.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/session/pbd_leave_request.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"

#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>
#include <latch>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::local_fight_fixture;
using pbd::test::peer_match_fixture;

#ifdef PBD_DIAGNOSTIC_BUILD
PBD_TEST(PbdReplaySession, ScriptedIntroClickStartsOnTheFirstFightBoundary)
{
	for (const u32 side : {1u, 2u})
	{
		const pbd::test::test_switches settings{{"PBD_REPLAY_CONTROL_TEST", side == 1 ? "31:l3" : "31:r3"},
			{"PBD_SESSION_REPLAY", {}}, {"PBD_REPLAY_END_INDEX", {}}};
		local_fight_fixture session;
		auto& playback = session.playback();
		playback.replay.takeover = true;
		diagnostic_hooks::configure_replay_script(session.engine(), playback);
		auto call = session.make_boundary();
		replay_steps intro{call.replays(), 31, false};
		diagnostic_hooks::scripted_replay_actions(intro);
		check(playback.takeover.auto_start && playback.takeover.phase == replay_takeover::phase::armed);
		replay_steps fight{call.replays(), 32, true};
		fight.prepare_control_boundary();
		check(!playback.takeover.auto_start && playback.takeover.phase == replay_takeover::phase::controlling);
		check(playback.replay.control_port == side && playback.takeover.start == 32);
	}
}

PBD_TEST(PbdReplaySession, ScriptedStickClicksAreWholeActionNames)
{
	const pbd::test::test_switches settings{{"PBD_REPLAY_CONTROL_TEST", "120:l3,120:r3,120:take1,121:speed3"},
		{"PBD_SESSION_REPLAY", {}}, {"PBD_REPLAY_END_INDEX", {}}};
	local_fight_fixture session;
	diagnostic_hooks::configure_replay_script(session.engine(), session.playback());
	const auto& actions = session.engine().diagnostic.replay.actions;
	check(actions.size() == 4);
	check(actions[0].boundary == 120 && actions[0].kind == 'l' && !actions[0].value);
	check(actions[1].kind == 'h' && !actions[1].value);
	check(actions[2].kind == 't' && actions[2].value == 1);
	check(actions[3].kind == 'v' && actions[3].value == 3);
}
#endif

PBD_TEST(PbdGameOverlay, ALocalMenuAnswersTheLauncherStopWithoutAPeer)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	overlay_controls controls{call.engine, call.match, call.practice, call.ppu, call.lobby(), call.confirmed(), 0, call.playback.replay.leave};
	const auto flag = session.directory.path / "STOP.flag";
	call.engine.stop_file.name(flag);
	check(!controls.leave_requested());
	std::ofstream(flag) << "stop";
	call.engine.stop_file.look();
	check(controls.leave_requested());
}

PBD_TEST(PbdGameOverlay, ANewPanelWaitsForTheHiddenSelectionToReleaseTheController)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto call = session.make_boundary();
	auto& lobby = call.match.lobby;
	lobby.selection = std::make_unique<hidden_selection::driver>();
	check(lobby.selection->begin({12, 32, 17, 3, 0}, pbd::test::select_tables(), 0));
	check(lobby.selection->hidden());
	auto& overlay = call.engine.game_overlay;
	overlay.command = test.directory / "menu.pbd";
	std::ofstream(overlay.command) << "PBD-MENU-1\ngeneration=4\nvisible=1\nkind=menu\ntitle=NEXT%20GAME\nrow=1|REMATCH|\n";
	overlay_controls controls{call.engine, call.match, call.practice, call.ppu, call.lobby(), call.confirmed(), 0, call.playback.replay.leave};
	controls.poll_command();
	check(call.engine.active.load() && lobby.set->healthy());
	check(!overlay.panel.visible && !overlay.claim && !overlay.stamp.valid);
	lobby.selection.reset();
	overlay.next_poll = {};
	const auto before = game_overlay::load();
	controls.poll_command();
	game_overlay::publish(before);
	check(overlay.panel.visible && overlay.panel.generation == 4 && overlay.claim);
}

PBD_TEST(PbdReplaySession, FastReplayPublicationUsesTheCurrentMatch)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	using namespace pbd::replay_viewer;
	struct restore_presentation
	{
		snapshot view = presentation.load();
		bool claimed = settings_menu::claim().exchange(false);
		u32 rate = host_pace::current();
		const pbd::test::restore_volume volume;
		~restore_presentation()
		{
			g_cfg.video.vblank_rate.set(rate);
			presentation.store(view);
			settings_menu::claim().store(claimed);
		}
	} saved;
	auto& engine = session.engine();
	auto& playback = session.playback();
	playback.replay.controls = true;
	engine.session.in_match = true;
	auto call = session.make_boundary();
	const pbd::test::running_ppu guest{*session.owner};
	for (const u32 previous_match : {0u, 2u})
	{
		snapshot previous;
		previous.enabled = previous.fast = 1;
		previous.match = previous_match;
		presentation.store(previous);
		pointer_surface surface;
		std::array<pointer_rectangle, 12> rectangles{};
		rectangles[0] = {100, 600, 200, 30, pointer_exit};
		surface.publish(previous, rectangles, 1);
		check(surface.press(110, 610));
		engine.session.matches = previous_match + 1;
		replay_steps steps{call.replays(), 0, false};
		playback.replay.round = 1;
		const bool pause_after = previous_match != 0;
		playback.replay.paused = pause_after;
		steps.go_to_round(2);
		const auto& fast = playback.replay.fast;
		check(fast.active && playback.rewind.seeking);
		settings_menu::claim().store(true);
		const auto before = memory_wait::generation();
		// Close Settings only once the replay has yielded its share of guest memory.
		{
			std::jthread close([&](std::stop_token stop)
				{
					while (!stop.stop_requested() && !(session.owner->state & cpu_flag::memory))
						std::this_thread::yield();
					settings_menu::claim().store(false);
				});
			check(!call.apply_replay_controls(0));
			check(!settings_menu::claimed() && memory_wait::generation() > before && guest.has_share());
		}
		check(fast.active && fast.to_match == engine.session.matches && fast.to_round == 2 && !playback.replay.paused);
		check(host_pace::current() == fast.rate && playback.rewind.seeking && playback.rewind.pause_after == pause_after);
		const auto current = presentation.load();
		check(current.match == engine.session.matches && current.enabled && current.fast);
		surface.publish(current, rectangles, 1);
		check(surface.take(page::none, replay_takeover::phase::watching, engine.session.matches) == pointer_discard);
		check(surface.press(110, 610));
		check(surface.take(page::none, replay_takeover::phase::watching, engine.session.matches) == pointer_exit);
		check(surface.take(page::none, replay_takeover::phase::watching, engine.session.matches) == pointer_none);
		check(steps.update_replay_round(1, true) && playback.replay.round == 2 && !fast.active);
		steps.prepare_control_boundary();
		check(!playback.rewind.seeking && playback.replay.paused == pause_after);
	}
}

PBD_TEST(PbdReplaySession, ARefusedSideChangeDoesNotStartTheTakeoverClock)
{
	local_fight_fixture session;
	auto& game = session.start_recorded_game();
	game.redirected = true;
	game.generation = session.engine().generation + 1;
	auto& playback = session.playback();
	playback.replay.takeover = true;
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 31, true};
	steps.take_over(1);
	check(!playback.replay.control_port && !playback.takeover.capture_pending);
	check(playback.takeover.phase == replay_takeover::phase::watching && !playback.takeover.deadline);
	game.generation = session.engine().generation;
	steps.take_over(1);
	check(playback.replay.control_port == 1 && playback.takeover.capture_pending);
	check(playback.takeover.phase == replay_takeover::phase::controlling && playback.takeover.deadline > 31);
}

PBD_TEST(PbdReplaySession, AQueuedTakeExpiresWithTheMatch)
{
	local_fight_fixture session;
	auto& playback = session.playback();
	playback.replay.takeover = true;
	auto call = session.make_boundary();
	replay_steps intro{call.replays(), 31, false};
	intro.take_over(2);
	intro.prepare_control_boundary();
	check(playback.takeover.auto_start && playback.takeover.phase == replay_takeover::phase::armed);
	session.engine().session.in_match = false;
	intro.prepare_control_boundary();
	check(!playback.takeover.auto_start && playback.takeover.phase == replay_takeover::phase::watching);
	check(!playback.takeover.port && !playback.replay.control_port);
}

PBD_TEST(PbdReplaySession, AWatchedRoundCanBeSelectedWithoutItsNativeMarker)
{
	local_fight_fixture session;
	auto& game = session.start_recorded_game();
	game.redirected = true;
	game.anchor = 10;
	auto& playback = session.playback();
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 20, false};
	steps.update_replay_round(40, true);
	check(playback.replay.round == 1 && !session.engine().direct_match.round_frame(1));
	playback.replay.round = 0;
	steps.go_to_round(1);
	const bool jumping = playback.replay.fast.active;
	steps.update_replay_round(40, true);
	check(jumping && !playback.replay.fast.active);
}

PBD_TEST(PbdReplaySession, AMissingSecondMarkerDoesNotOverwriteTheFirstFight)
{
	local_fight_fixture session;
	auto& game = session.start_recorded_game();
	game.redirected = true;
	game.anchor = 10;
	game.round_starts[0] = 5;
	game.captured_round_mask.store(1);
	auto& replay = session.playback().replay;
	auto call = session.make_boundary();
	auto steps = call.replays();
	check(steps.update_replay_round(40, true) && replay.round == 1);
	check(!steps.update_replay_round(70, false));
	vm::write32(game_address::round_ordinal, 1);
	check(steps.update_replay_round(90, true) && replay.round == 2);
	replay.was_fighting = true;
	check(!steps.update_replay_round(91, true) && replay.round == 2);
	check(replay.viewer_rounds.size() == 2 && replay.viewer_rounds[0].fight == match_frame(session.engine(), 40));
	check(replay.viewer_rounds[1].fight == match_frame(session.engine(), 90));
	check(!session.engine().direct_match.round_frame(2));
}

PBD_TEST(PbdReplaySession, AJumpFromAnEarlierCheckpointPlaysUpToTheRequestedFight)
{
	local_fight_fixture session;
	auto& playback = session.playback();
	auto& point = playback.rewind.points.emplace_back(std::make_unique<rewind_point>());
	point->anchor.match = 1;
	point->anchor.frame = 30;
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 90, true};
	steps.seek_after_restore(60, true);
	check(playback.rewind.seek_frame == 60 && playback.rewind.pause_after);
	steps.finish_fast_playback(59);
	const bool advancing = playback.replay.fast.active;
	steps.finish_fast_playback(60);
	check(advancing && !playback.replay.fast.active);
	steps.prepare_control_boundary();
	check(playback.replay.paused && !playback.rewind.seeking);
	steps.set_pause(false);
}

PBD_TEST(PbdReplaySession, ANewFrameTargetSupersedesTheRoundJump)
{
	local_fight_fixture session;
	auto& playback = session.playback();
	playback.rewind.enabled = true;
	playback.replay.round = 1;
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 31, true};
	steps.go_to_round(2);
	check(playback.replay.fast.active);
	steps.seek_to(200);
	playback.replay.was_fighting = false;
	steps.update_replay_round(50, true);
	const bool still_seeking = playback.replay.fast.active;
	steps.finish_fast_playback(200 + session.engine().session.match_start);
	check(still_seeking && !playback.replay.fast.active);
}

PBD_TEST(PbdReplaySession, FastForwardAnswersExitBeforeArrival)
{
	using namespace pbd::replay_viewer;
	for (const bool seeking : {false, true})
	{
		local_fight_fixture session;
		auto& playback = session.playback();
		session.practice().enabled = playback.replay.takeover_fast = false;
		playback.replay.controls = playback.replay.fast.active = true;
		playback.rewind.seeking = seeking;
		snapshot view;
		view.enabled = view.fast = view.match = 1;
		std::array<pointer_rectangle, 12> areas{};
		areas[0] = {100, 600, 200, 30, pointer_exit};
		pointer_ui.clear();
		pointer_ui.publish(view, areas, 1);
		check(pointer_ui.press(110, 610));
		auto call = session.make_boundary();
		const auto before = presentation.load();
		check(!call.apply_replay_controls(31));
		presentation.store(before);
		check(session.engine().session.pending_end == user_stopped);
		check(pointer_ui.take(page::none, replay_takeover::phase::watching, 1) == pointer_none);
		pointer_ui.clear();
	}
}

PBD_TEST(PbdReplaySession, ASecondPadHeldAcrossFastForwardMustReleaseBeforeOpeningOptions)
{
	local_fight_fixture session;
	auto& playback = session.playback();
	playback.replay.controls = playback.replay.fast.active = true;
	playback.replay.pad_prev = pad_bits::start;
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 31, true};
	end_replay_fast(session.engine().pacing, playback, 31, 1);
	steps.act_on_pad({0, pad_bits::start}, pad_bits::start);
	check(playback.replay.viewer.menu == replay_viewer::page::none && !playback.replay.paused);
	steps.act_on_pad({}, 0);
	steps.act_on_pad({0, pad_bits::start}, pad_bits::start);
	check(playback.replay.viewer.menu == replay_viewer::page::playback && playback.replay.paused);
	steps.set_pause(false);
}

PBD_TEST(PbdReplaySession, ABookmarksReplyIsLookedForAtIntervals)
{
	local_fight_fixture session;
	auto& playback = session.playback();
	playback.replay.controls = true;
	playback.replay.takeover_fast = session.practice().enabled = false;
	const auto path = session.directory.path / "bookmark.json";
	std::ofstream(path, std::ios::binary) << "{\"requestId\":3,\"ok\":true}";
	playback.replay.bookmark_reply = path;
	playback.replay.bookmark_request = 3;
	playback.replay.viewer_bookmarked = replay_viewer::bookmark_state::saving;
	u32 index = 31;
	const bool fighting = true;
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), index, fighting};
	constexpr u64 now = 1'000;
	playback.replay.bookmark_requested_at = now;
	playback.replay.bookmark_next_look = now + 100;
	steps.read_bookmark_reply(now + 99);
	check(playback.replay.viewer_bookmarked == replay_viewer::bookmark_state::saving);
	steps.read_bookmark_reply(now + 100);
	check(playback.replay.viewer_bookmarked == replay_viewer::bookmark_state::saved && playback.replay.bookmark_next_look == now + 200);

	// The old reply stays on disk while a new request waits.
	playback.replay.bookmark_request = 4;
	playback.replay.viewer_bookmarked = replay_viewer::bookmark_state::saving;
	playback.replay.bookmark_requested_at = now + 200;
	steps.read_bookmark_reply(now + 10'200);
	check(playback.replay.viewer_bookmarked == replay_viewer::bookmark_state::saving);
	steps.read_bookmark_reply(now + 10'299);
	check(playback.replay.viewer_bookmarked == replay_viewer::bookmark_state::saving);
	steps.read_bookmark_reply(now + 10'300);
	check(playback.replay.viewer_bookmarked == replay_viewer::bookmark_state::saving);

	// The pad path also collects a ready reply when the viewer has no input.
	std::ofstream(path, std::ios::binary) << "{\"requestId\":4,\"ok\":true}";
	playback.replay.bookmark_next_look = 0;
	steps.act_on_pad({}, 0);
	check(playback.replay.viewer_bookmarked == replay_viewer::bookmark_state::saved);
}

PBD_TEST(PbdReplaySession, OnlyTheCurrentBookmarkCanFinishAfterARetry)
{
	local_fight_fixture session;
	auto& replay = session.playback().replay;
	replay.bookmark_reply = session.directory.path / "bookmark.json";
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 31, true};
	steps.bookmark_situation(100);
	steps.bookmark_situation(10'100);
	check(replay.bookmark_request == 1 && replay.viewer_bookmarked == replay_viewer::bookmark_state::saving);
	steps.bookmark_situation(10'101);
	check(replay.bookmark_request == 2);
	std::ofstream(replay.bookmark_reply) << R"({"requestId":1,"ok":true})";
	steps.read_bookmark_reply(20'200);
	check(replay.viewer_bookmarked == replay_viewer::bookmark_state::saving);
	std::ofstream(replay.bookmark_reply) << R"({"requestId":2,"ok":false})";
	steps.read_bookmark_reply(20'300);
	check(replay.viewer_bookmarked == replay_viewer::bookmark_state::failed);
	std::ofstream(replay.bookmark_reply) << R"({"requestId":2,"ok":true})";
	steps.read_bookmark_reply(20'400);
	check(replay.viewer_bookmarked == replay_viewer::bookmark_state::failed);
}

PBD_TEST(PbdReplaySession, SettingsReturnsFreshControlsToBothPortsAtClose)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 31, true};
	settings_menu::release_pad(pad_bits::circle);
	const auto input = steps.read_controls({pad_bits::circle | pad_bits::left, pad_bits::square});
	settings_menu::release_pad(0);
	check(input.pads[0] == pad_bits::left && input.pads[1] == pad_bits::square);
}

PBD_TEST(PbdReplaySession, AMenuClaimCancelsTheReplayLeaveHoldOnBothPorts)
{
	for (const bool fast : {false, true})
	{
		local_fight_fixture session;
		auto call = session.make_boundary();
		replay_steps steps{call.replays(), 31, true};
		session.playback().replay.paused = !fast;
		session.playback().rewind.seeking = fast;
		constexpr u16 chord = pad_bits::select | pad_bits::start;
		const auto read = [&](bool claimed, u32 ms)
		{
			call.engine.game_overlay.claim = claimed;
			const auto input = steps.read_controls({chord, chord});
			if (claimed)
				check(!input.word && !input.keys && !input.pads[0] && !input.pads[1]);
			return steps.leave_held(std::array{input.pads[0], input.pads[1], input.keys},
				session_clock::time_point{std::chrono::seconds(1)} + std::chrono::milliseconds(ms));
		};
		check(!read(false, 0) && !read(true, 1900) && !read(true, 4000));
		check(!read(false, 4100) && !read(false, 6099) && read(false, 6100));
	}
}

PBD_TEST(PbdReplaySession, OneDeviceHoldsStartAndSelectToLeave)
{
	constexpr u16 chord = pad_bits::select | pad_bits::start;
	const auto after = [](u32 ms)
	{
		return session_clock::time_point{std::chrono::seconds(1)} + std::chrono::milliseconds(ms);
	};
	live_stats::leave_hold hold;
	const auto read = [&](u16 first, u16 second, u32 ms)
	{
		return hold.read(std::array<u16, 3>{first, second, 0}, after(ms));
	};
	check(!read(pad_bits::select, pad_bits::start, 0).done);
	const auto split = read(pad_bits::select, pad_bits::start, 5000);
	check(split.select && !split.done && !split.ms, "two controllers with one button each left");
	// The second controller's hold does not carry on the first one's.
	check(!read(chord, 0, 6000).done && !read(chord, chord, 7500).done && !read(0, chord, 7900).done);
	check(!read(0, chord, 9800).done && read(0, chord, 9900).done);
}

PBD_TEST(PbdReplaySession, HoldingStartAndSelectLeavesOnlyASessionWithNoEndYet)
{
	constexpr u16 chord = pad_bits::select | pad_bits::start;
	constexpr session_clock::time_point pressed{std::chrono::seconds(1)};
	const auto after = [&](u32 ms)
	{
		return pressed + std::chrono::milliseconds(ms);
	};
	replay_pacing::channel pacing;
	auto engine = std::make_unique<rollback_engine>(pacing, configuration::current());
	live_stats::leave_hold hold;
	check(!leave_asked(engine->session, engine->shown_stats(), hold, chord, after(0)) &&
		  !leave_asked(engine->session, engine->shown_stats(), hold, chord, after(1999)));
	check(!leave_asked(engine->session, engine->shown_stats(), hold, pad_bits::select, after(2000)), "a released chord left the session");
	check(!leave_asked(engine->session, engine->shown_stats(), hold, chord, after(2100)) &&
			  !leave_asked(engine->session, engine->shown_stats(), hold, chord, after(4099)),
		"the hold went on from before the release");
	check(engine->session.pending_end == collecting);
	engine->session.pending_end = guard_failed;
	check(!leave_asked(engine->session, engine->shown_stats(), hold, chord, after(4100)) && engine->session.pending_end == guard_failed,
		"the hold replaced a decided ending");
	engine->session.pending_end = collecting;
	check(leave_asked(engine->session, engine->shown_stats(), hold, chord, after(4200)) && engine->session.pending_end == user_stopped);
}

PBD_TEST(PbdReplaySession, ARefusedRestoreFromOptionsReleasesOnlyTheMenusPause)
{
	for (const bool paused : {false, true})
		for (const bool retry : {false, true})
		{
			local_fight_fixture session;
			auto& playback = session.playback();
			session.practice().enabled = playback.replay.takeover_fast = false;
			session.engine().active.store(true);
			playback.replay.paused = paused;
			playback.replay.controls = playback.replay.takeover = true;
			playback.replay.control_port = playback.takeover.port = 1;
			playback.takeover.phase = replay_takeover::phase::controlling;
			playback.takeover.deadline = 630;
			auto call = session.make_boundary();
			replay_steps steps{call.replays(), 31, true};
			const auto press = [&](u16 button)
			{
				steps.act_on_pad({}, 0);
				steps.act_on_pad({button, 0}, button);
			};
			press(pad_bits::start);
			check(playback.replay.paused && playback.replay.viewer.menu == replay_viewer::page::takeover_options);
			press(pad_bits::down);
			if (!retry)
				press(pad_bits::down);
			press(pad_bits::cross);
			check(playback.takeover.refusal == replay_takeover::refusal::anchor_missing);
			check(playback.replay.viewer.menu == replay_viewer::page::none && playback.replay.paused == paused);
			check(playback.takeover.ignore_pad_until_release && !playback.replay.pad);
			check(playback.takeover.phase == replay_takeover::phase::controlling && session.engine().session.pending_end == collecting);
		}
}

PBD_TEST(PbdReplaySession, RetryAndReturnOwnHeldButtonsUntilRelease)
{
	for (const u32 side : {1u, 2u})
		for (const u16 button : {u16{0x0040}, u16{0x0020}})
		{
			local_fight_fixture session;
			auto& engine = session.engine();
			auto& playback = session.playback();
			auto& practice = session.practice();
			practice.enabled = false;
			playback.replay.controls = true;
			playback.replay.takeover = true;
			playback.replay.takeover_fast = false;
			playback.replay.control_port = side;
			playback.replay.input_port = 2;
			playback.takeover.phase = replay_takeover::phase::controlling;
			playback.takeover.start = 30;
			playback.takeover.deadline = 630;
			// No moment was kept, so each restore is refused, which only a session that still runs can notice.
			engine.active.store(true);
			engine.carried.last_fight_index = 30;
			u32 index = 31;
			const bool fighting = true;
			auto call = session.make_boundary();
			replay_steps steps{call.replays(), index, fighting};
			const auto poll = [&](u16 pad)
			{
				steps.act_on_pad({0, pad}, pad);
			};
			playback.replay.viewer.barrier(0);
			poll(static_cast<u16>(0x0100 | button));
			check(playback.takeover.ignore_pad_until_release, "Retry/Return must claim the chord when dispatched");
			check(engine.session.pending_end == collecting && playback.takeover.refusal == replay_takeover::refusal::anchor_missing);
			if (button == 0x0020)
			{
				playback.takeover.phase = replay_takeover::phase::watching;
				playback.replay.control_port = 0;
			}
			// The restore has a separate device read. Its neutral result cannot release the host's chord.
			playback.replay.viewer.barrier(0);
			for (const u16 held : {u16(0x0100 | button), button, u16(0x0100), button})
			{
				poll(held);
				check(playback.replay.pad == 0 && playback.takeover.ignore_pad_until_release,
					"Retry/Return owns both chord buttons through either release order");
				check(engine.session.pending_end == collecting);
				check(!playback.replay.paused, "A held Return chord must not pause the resumed recording");
			}
			poll(0);
			check(!playback.takeover.ignore_pad_until_release);
			playback.takeover.phase = replay_takeover::phase::controlling;
			playback.replay.control_port = side;
			poll(button);
			check(playback.replay.pad == button, "A fresh attack after release must reach either taken side");
		}
}

namespace
{
	// A take of the left fighter at its end prompt, ten updates after the moment that Retry and Return go back to.
	void reach_end_prompt(local_fight_fixture& session)
	{
		auto& engine = session.engine();
		auto& playback = session.playback();
		session.practice().enabled = false;
		playback.replay.takeover = true;
		engine.rows.inputs.resize(64);
		engine.rows.extend(false);
		auto call = session.make_boundary();
		call.replays().request_takeover_capture(30);
		check(call.replays().capture_takeover(30), "no moment to go back to");
		playback.takeover.port = 1;
		replay_steps{call.replays(), 40, false}.show_prompt(0);
		engine.active.store(true);
	}
} // namespace

PBD_TEST_IN(local_fight_fixture, PbdReplayTakeover, ARetryThatFindsThisPcBusyKeepsThePromptForTheNextOne)
{
	const test::no_kernel_objects quiet;
	local_fight_fixture session;
	auto& engine = session.engine();
	auto& playback = session.playback();
	reach_end_prompt(session);
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 40, false};
	// The record writer is one row behind.
	engine.rows.published.store(1);
	steps.try_again();
	check(playback.takeover.refusal == replay_takeover::refusal::writer_busy);
	check(engine.session.pending_end == collecting && engine.active.load() && playback.replay.paused);
	check(playback.takeover.phase == replay_takeover::phase::end_prompt && playback.takeover.port == 1 && !playback.takeover.choice);
	check(playback.takeover.keyframe.checkpoint.valid && !playback.takeover.ignore_pad_until_release && !playback.takeover.bridge.active);

	// The next choice is taken too. By now the writer is done and pauses when asked, and a lock of the game is in the way.
	engine.rows.published.store(0);
	std::latch running{1};
	std::jthread writer([&](std::stop_token stop)
		{
			running.count_down();
			while (!stop.stop_requested())
			{
				playback.takeover.rewind_pause.pause_if_drained(0);
				std::this_thread::yield();
			}
		});
	running.wait();
	steps.try_again();
	writer.request_stop();
	writer.join();
	check(playback.takeover.refusal == replay_takeover::refusal::guest_locks_busy);
	check(engine.session.pending_end == collecting && playback.replay.paused && playback.takeover.phase == replay_takeover::phase::end_prompt);
}

PBD_TEST_IN(local_fight_fixture, PbdReplayTakeover, TheViewerCanLeaveAfterAReturnThatFoundThisPcBusy)
{
	const test::no_kernel_objects quiet;
	local_fight_fixture session;
	auto& engine = session.engine();
	auto& playback = session.playback();
	reach_end_prompt(session);
	auto call = session.make_boundary();
	engine.rows.published.store(1);
	replay_steps{call.replays(), 40, false}.return_to_replay();
	check(engine.session.pending_end == collecting && playback.replay.paused);
	check(playback.takeover.phase == replay_takeover::phase::end_prompt);
	constexpr u16 chord = pad_bits::select | pad_bits::start;
	constexpr session_clock::time_point now{std::chrono::seconds(1)};
	check(!call.replays().leave_held({&chord, 1}, now));
	check(call.replays().leave_held({&chord, 1}, now + std::chrono::seconds(5)) && engine.session.pending_end == user_stopped);
}

PBD_TEST_IN(local_fight_fixture, PbdReplayTakeover, AMomentThatIsGoneLeavesThePrompt)
{
	const test::no_kernel_objects quiet;
	local_fight_fixture session;
	auto& engine = session.engine();
	auto& playback = session.playback();
	reach_end_prompt(session);
	auto call = session.make_boundary();
	engine.session.matches = 2;
	replay_steps{call.replays(), 40, false}.try_again();
	check(playback.takeover.refusal == replay_takeover::refusal::session_changed);
	check(engine.session.pending_end == collecting && playback.replay.paused);
	check(playback.takeover.phase == replay_takeover::phase::end_prompt);
}

PBD_TEST(PbdReplayTakeover, OnlyARefusalThatCanPassKeepsThePrompt)
{
	using replay_takeover::may_pass;
	using replay_takeover::refusal;
	check(may_pass(refusal::journal_plan_allocation_failed), "a plan this PC had no memory for yet");
	check(may_pass(refusal::writer_busy) && may_pass(refusal::render_busy) && may_pass(refusal::guest_locks_busy));
	for (const auto gone : {refusal::anchor_missing, refusal::session_changed, refusal::journal_full, refusal::journal_page_unmapped,
			 refusal::restore_write_failed, refusal::writer_rewind_timeout})
		check(!may_pass(gone), replay_takeover::name(gone));
}

PBD_TEST(PbdReplaySession, AFailedMenuEntryDoesNotLoseTheObservedRound)
{
	local_fight_fixture session;
	session.practice().enabled = false;
	session.engine().session.in_match = true;
	auto& replay = session.playback().replay;
	replay.takeover_fast = false;
	auto call = session.make_boundary();
	bool started;
	{
		pbd::test::failing_allocations fail;
		started = call.replays().update_replay_round(40, true);
	}
	check(started && replay.round == 1 && replay.viewer_rounds.empty());
}

PBD_TEST(PbdReplaySession, AFailedTakeKeepsTheRecordingAtTheSameBoundary)
{
	local_fight_fixture session;
	session.practice().enabled = false;
	auto& game = session.start_recorded_game();
	game.redirected = true;
	game.generation = session.engine().generation;
	game.anchor = 30;
	const std::array<u16, 2> recorded{0x0080, 0x0010};
	game.inputs.push_back({1, 0, recorded});
	session.engine().session.segments.last_scene[0] = supported_game::scene::round_play;
	vm::write32(0x104cce40, 0);
	auto& playback = session.playback();
	playback.replay.takeover = playback.replay.controls = true;
	auto call = session.make_boundary();
	replay_steps steps{call.replays(), 30, true};
	steps.take_over(2);
	playback.replay.pad = 0x0040;
	update_sample row{};
	tick_sample tick{};
	check(!call.choose_direct_input(30, row) && row.raw[1] != recorded[1]);
	check(playback.takeover.capture_pending && session.engine().direct_match.follows_recording());
	{
		pbd::test::failing_allocations fail{4096};
		steps.finish_takeover_capture(30, tick, row);
	}
	check(!playback.takeover.keyframe.checkpoint.valid && row.raw == recorded);
	check(session.engine().direct_match.follows_recording() && game.logical_position == 0);
	check(!playback.replay.taken && !playback.replay.control_port && !playback.takeover.deadline);
	check(playback.takeover.phase == replay_takeover::phase::watching);
}

PBD_TEST(PbdGameOverlay, APracticeOfferInterruptsTheLeaveHoldEvenOnALocalHide)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	call.practice.enabled = true;
	overlay_controls controls{call.engine, call.match, call.practice, call.ppu, call.lobby(), call.confirmed(), 0, call.playback.replay.leave};
	constexpr u16 chord = pad_bits::select | pad_bits::start;
	constexpr session_clock::time_point now{std::chrono::seconds(1)};
	check(!call.replays().leave_held({&chord, 1}, now));
	const auto previous = game_overlay::load();
	game_overlay::snapshot offer{};
	offer.visible = true;
	offer.kind = game_overlay::panel_kind::prompt;
	offer.row_count = 2;
	offer.timer.present = true;
	offer.timer.total_ms = 15000;
	controls.apply_panel(std::move(offer));
	call.engine.game_overlay.ignore_until_release = false;
	controls.apply_panel({});
	game_overlay::publish(previous);
	check(!call.replays().leave_held({&chord, 1}, now + std::chrono::seconds(3)));
	check(call.engine.session.pending_end == collecting);
	check(call.replays().leave_held({&chord, 1}, now + std::chrono::seconds(5)));
}
