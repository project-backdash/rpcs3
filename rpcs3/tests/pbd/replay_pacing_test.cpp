#include "pbd_test.h"

#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Emu/PBD/emulator/session/pbd_host_pace.h"
#include "Emu/RSX/Core/RSXDisplay.h"
#include "Emu/Cell/lv2/sys_rsx.h"
#include "Emu/PBD/emulator/session/pbd_upstream_counters.h"
#include "Emu/PBD/emulator/diagnostics/pbd_exact_frame_capture.h"

using pbd::test::check;

PBD_TEST(PbdReplayPacing, OrdinaryDrawingCannotCancelAWithheldFrame)
{
	rsx::frame_skip_state frames;
	frames.advance(3, 1, true);
	check(frames.skip_current_frame && frames.skip_frame_ctr == 1);
	frames.advance(3, 1, false);
	check(!frames.skip_current_frame);
	frames.advance(3, 1, false);
	check(frames.skip_current_frame && frames.skip_frame_ctr == -1);
	frames.advance(3, 1, true);
	check(frames.skip_current_frame && frames.skip_frame_ctr == 0);
}

PBD_TEST(PbdReplayPacing, EachBufferKeepsItsOwnSkipUntilFlipped)
{
	for (const bool skip : {true, false})
	{
		rsx::display_flip_info_t info{};
		info.push({1, {}, {}, skip});
		info.push({2, {}, {}, !skip});
		check(info.pop(1) && info.skip_frame == skip);
		check(info.pop(2) && info.skip_frame != skip);
	}
}

PBD_TEST(PbdReplayPacing, AWatchTakesExactWithholdAndGivesItBack)
{
	pbd::replay_pacing::channel pacing;
	pacing.exact.store(1);
	const u32 saved = pacing.suspend_exact_withhold();
	check(saved == 1 && pacing.exact.load() == 0);
	pacing.resume_exact_withhold(saved);
	check(pacing.exact.load() == 1);
}

PBD_TEST(PbdReplayPacing, ThePlayersRateComesBackThroughNestedPaces)
{
	namespace pace = pbd::host_pace;
	struct restore_rate
	{
		u32 rate = pace::current();
		~restore_rate()
		{
			g_cfg.video.vblank_rate.set(rate);
		}
	} restore;
	g_cfg.video.vblank_rate.set(75);
	pbd::replay_pacing::channel pacing;
	pace::put_back(pacing);
	check(pace::current() == 75 && pace::player(pacing) == 75 && !pacing.vblank_request.load(), "nothing was put back, yet a rate was asked for");
	// A fast forward, a load inside it, and the load's end back to the fast forward.
	pace::run_at(pacing, 240);
	pace::run_at(pacing, 600);
	check(pace::current() == 600 && pacing.vblank_request.load() == 600 && pace::player(pacing) == 75);
	pace::run_at(pacing, 240);
	check(pace::current() == 240 && pace::player(pacing) == 75);
	pace::put_back(pacing);
	check(pace::current() == 75 && pacing.vblank_request.load() == 75);
	// Back at the player's rate, a rate the player sets later is the one kept.
	g_cfg.video.vblank_rate.set(60);
	pace::run_at(pacing, 120);
	pace::put_back(pacing);
	check(pace::current() == 60);
}

PBD_TEST(PbdReplayPacing, AWatcherDrawsACatchUpOnScreenAtTheLivePace)
{
	constexpr u64 period = 16'666; // microseconds: the live game's 60 Hz
	pbd::replay_pacing::watcher_draws draws;
	check(!draws.skip(true, false, 1'000'000, period), "the first frame of a catch-up on screen is drawn");
	check(draws.skip(true, false, 1'002'000, period) && draws.skip(true, false, 1'016'665, period),
		"the frames inside the live frame period skip the scene's draw calls");
	check(!draws.skip(true, false, 1'017'000, period), "the first frame of the next live frame period is drawn");
	check(draws.skip(true, false, 1'033'000, period) && !draws.skip(true, false, 1'033'332, period),
		"drawn frames keep the live frame grid");
	check(!draws.skip(true, false, 1'100'000, period) && draws.skip(true, false, 1'110'000, period) &&
			  !draws.skip(true, false, 1'116'666, period),
		"a frame a period or more late is drawn and starts the grid again");
	check(draws.skip(true, true, 1'120'000, period) && draws.skip(true, true, 1'140'000, period),
		"a catch-up under the cover skips every frame's draw calls");
	check(!draws.skip(true, false, 1'141'000, period), "a catch-up that leaves the cover draws its next frame");
	check(!draws.skip(false, false, 1'142'000, period) && !draws.skip(false, true, 1'143'000, period),
		"the live pace keeps the watch's own draw setting");
}

PBD_TEST(PbdReplayPacing, VblankPollsLeaveTheWithheldBufferQueued)
{
	rsx::display_flip_info_t info{};
	info.push({1, {}, {}, true});
	u64 first = umax, notifications = 0;
	unsigned ends = 0;
	for (const u64 current : {4, 4, 4, 5})
	{
		if (rsx::defer_flip(true, true, current, first, notifications))
			continue;
		check(current == 5 && info.pop(1) && info.skip_frame);
		++ends;
	}
	check(ends == 1 && notifications == 1 && first == umax && info.buffer_queue.empty());
}

PBD_TEST(PbdReplayPacing, AFlipWaitingForItsVblankIsForgottenOnceFastPlaybackPresentsIt)
{
	u64 first = umax, notifications = 0;
	check(rsx::defer_flip(true, true, 4, first, notifications) && first == 4);
	check(!rsx::defer_flip(false, true, 4, first, notifications) && first == umax);
	// Back at the normal pace the next flip waits for a vblank of its own and is told of once.
	notifications = 0;
	check(rsx::defer_flip(true, true, 9, first, notifications) && first == 9);
	check(!rsx::defer_flip(true, true, 10, first, notifications) && notifications == 1 && first == umax);
}

PBD_TEST(PbdReplayPacing, ARejectedPictureStaysFinishedWhenFormattingFails)
{
	pbd::diagnostic_output output;
	std::vector<bool> done(1);
	bool called = false;
	pbd::frame_presentation::finish_target(done[0], output, [&]() -> std::string
		{
			called = true;
			throw std::bad_alloc{};
		});
	check(called && done[0]);
}

PBD_TEST(PbdReplayPacing, FirstCorrectionAtGetZeroHasRealFrames)
{
	struct publication
	{
		u32 value = 0;
		u32 load(std::memory_order order) const
		{
			check(order == std::memory_order_acquire);
			return value;
		}
	};
	struct
	{
		publication marker_write;
		std::array<std::atomic<u64>, 1> markers{};
	} pacing;
	check(!rsx::correction_marker(pacing, 0));
	constexpr u64 first = u64{2} << 32;
	pacing.markers[0].store(first, std::memory_order_release);
	check(!rsx::correction_marker(pacing, 0));
	pacing.marker_write.value = 1;
	const u64 marker = rsx::correction_marker(pacing, 0);
	check(static_cast<u32>(marker) == 0 && (marker >> 32) == 2);
	check(!rsx::correction_marker(pacing, 1));
}

PBD_TEST(PbdReplayPacing, FastPlaybackCompletesBothPendingFlips)
{
	rsx::display_flip_info_t queue{};
	u64 first = umax, notifications = 0;
	queue.push({1, {}, {}, false});
	check(rsx::defer_flip(true, true, 4, first, notifications));
	queue.push({2, {}, {}, false});
	++notifications; // on_flip_queued while the first is pending
	check(rsx::defer_flip(true, true, 4, first, notifications));
	check(!rsx::defer_flip(false, true, 4, first, notifications));
	check(queue.pop(2) && queue.buffer_queue.empty() && std::exchange(notifications, 0) == 2);
	queue.push({3, {}, {}, false});
	check(rsx::defer_flip(true, true, 7, first, notifications));
	check(!rsx::defer_flip(true, true, 8, first, notifications) && queue.pop(3) && notifications == 1);
	notifications = 0;
	check(!rsx::defer_flip(false, false, 8, first, notifications) && notifications == 1);
}

PBD_TEST(PbdReplayPacing, OnlyTheGameThatCompletedTwiceCanReceiveTheSecondDone)
{
	for (bool reboot : {false, true})
	{
		pbd_flip_forget_owed();
		atomic_be_t<u32> flags{0};
		pbd_complete_flip(flags);
		pbd_complete_flip(flags);
		const auto absorbed = g_pbd_flip_double_done.load();
		if (reboot)
		{
			pbd_flip_forget_owed();
			flags = 0;
		}
		pbd_reset_flip(flags, 1, 0x7fffffff, 0);
		check(flags.load() == (reboot ? 0u : 0x80000000u));
		check(g_pbd_flip_double_done.load() == absorbed);
		pbd_reset_flip(flags, 1, 0x7fffffff, 0);
		check(!flags.load());
	}
}
