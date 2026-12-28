#include "local_fight_fixture.h"
#include "peer_match_fixture.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_presentation.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/session/pbd_leave_request.h"

#include <fstream>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::local_fight_fixture;
using pbd::test::peer_match_fixture;

PBD_TEST(PbdReplaySession, FastReplayPublicationUsesTheCurrentMatch)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	using namespace pbd::replay_viewer;
	struct restore_presentation
	{
		snapshot view = presentation.load();
		bool claimed = settings_menu::claim().exchange(true);
		~restore_presentation()
		{
			presentation.store(view);
			settings_menu::claim().store(claimed);
		}
	} saved;
	auto& engine = session.engine();
	auto& playback = session.playback();
	playback.replay.controls = playback.replay.fast.active = true;
	engine.session.in_match = true;
	auto call = session.make_boundary();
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
		check(!call.apply_replay_controls(0));
		const auto current = presentation.load();
		check(current.match == engine.session.matches && current.enabled && current.fast);
		surface.publish(current, rectangles, 1);
		check(surface.take(page::none, replay_takeover::phase::watching, engine.session.matches) == pointer_discard);
		check(surface.press(110, 610));
		check(surface.take(page::none, replay_takeover::phase::watching, engine.session.matches) == pointer_exit);
		check(surface.take(page::none, replay_takeover::phase::watching, engine.session.matches) == pointer_none);
	}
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
	const auto now = steady_ms();
	playback.replay.bookmark_requested_at = now;
	playback.replay.bookmark_next_look = now + 60'000;
	steps.act_on_pad({}, 0);
	const auto early = playback.replay.viewer_bookmarked;
	playback.replay.bookmark_next_look = 0;
	steps.act_on_pad({}, 0);
	check(early == replay_viewer::bookmark_state::saving, "the reply was read again before its next look was due");
	check(playback.replay.viewer_bookmarked == replay_viewer::bookmark_state::saved && playback.replay.bookmark_next_look >= now + 100);
}

PBD_TEST(PbdReplaySession, HoldingStartAndSelectLeavesOnlyASessionWithNoEndYet)
{
	constexpr u16 chord = pad_bits::select | pad_bits::start;
	const session_clock::time_point pressed = session_clock::now();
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
	check(playback.takeover.keyframe.valid && !playback.takeover.ignore_pad_until_release && !playback.takeover.bridge.active);

	// The next choice is taken too. By now the writer is done, and a lock of the game is the one in the way.
	engine.rows.published.store(0);
	steps.try_again();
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
	const auto now = session_clock::now();
	check(!call.replays().leave_held(chord, now));
	check(call.replays().leave_held(chord, now + std::chrono::seconds(5)) && engine.session.pending_end == user_stopped);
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
