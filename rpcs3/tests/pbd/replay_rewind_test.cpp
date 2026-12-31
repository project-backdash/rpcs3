#include "pbd_test.h"
#include "failing_allocations.h"
#include <new>
#include "Emu/PBD/core/replay/pbd_page_journal.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_model.h"
#include "Emu/PBD/core/replay/pbd_replay_checkpoint.h"

#include <array>
#include <vector>

using pbd::test::check;
using namespace pbd::replay_rewind;

PBD_TEST(PbdReplayRewind, CapturesOneCheckpointPerSecondOfFightAndEveryRoundStart)
{
	check(capture_due(true, true, false, false, 0, 500));  // the first fight boundary
	check(!capture_due(false, true, true, false, 0, 500)); // a taken side: the replay no longer plays the recording
	check(!capture_due(true, false, true, false, 0, 500)); // between rounds the render thread owns the frame object
	check(!capture_due(true, true, false, true, 500, 500 + spacing - 1));
	check(capture_due(true, true, false, true, 500, 500 + spacing));
	check(capture_due(true, true, true, true, 500, 510));  // a round start is always kept
	check(!capture_due(true, true, true, true, 900, 600)); // behind the newest after a restore: wait until past it
	check(!capture_due(true, true, false, true, 900, 900));
}

PBD_TEST(PbdReplayRewind, RestoresTheNewestCheckpointThatCanReachTheTarget)
{
	const std::vector<point> points{{100, 1, 0, 1, true}, {160, 1, 60, 1}, {220, 1, 120, 1}, {700, 1, 600, 2, true}, {760, 1, 660, 2}};
	check(restore_choice(points, 1, 0) == 0u);
	check(restore_choice(points, 1, 59) == 0u);
	check(restore_choice(points, 1, 60) == 0u);
	check(restore_choice(points, 1, 599) == 2u);
	check(restore_choice(points, 1, 5000) == 4u);
	check(!restore_choice(points, 2, 100));
	check(!restore_choice({}, 1, 100));
	const std::vector<point> later{{300, 1, 200, 1}, {360, 1, 260, 1}};
	check(restore_choice(later, 1, 50) == 0u); // before the first: the earliest moment still held
	check(round_choice(points, 1, 2) == 3u && round_choice(points, 1, 1) == 0u);
	check(!round_choice(points, 1, 3) && !round_choice(later, 1, 1)); // only a pinned start counts
}

PBD_TEST(PbdReplayRewind, CompressionBlocksOnlyFoldsThatNeedItsPages)
{
	std::vector<point> points{{0, 1}, {60, 1}, {90, 1}, {120, 1}, {210, 1}, {300, 1}};
	points[2].packing = true;
	check(eviction_choice(points, 101, 100) == 1u);
	points[0].packing = true;
	check(eviction_choice(points, 101, 100) == 4u);
	points[4].packing = true;
	check(!eviction_choice(points, 101, 100));
}

PBD_TEST(PbdReplayRewind, ThinsEvenlyAndKeepsTheEndsAndRoundStarts)
{
	std::vector<point> points{{0, 1, 0, 1, true}, {60, 1, 60, 1}, {120, 1, 120, 1}, {150, 1, 150, 2, true}, {210, 1, 210, 2}, {270, 1, 270, 2}};
	check(!eviction_choice(points, 100, 100));
	// Unpinned middles: 60 (span 120), 120 (span 90), 210 (span 120). The closest neighbours go first.
	check(eviction_choice(points, 101, 100) == 2u);
	points.erase(points.begin() + 2);
	check(eviction_choice(points, 101, 100) == 3u); // now 60 spans 150 and 210 spans 120
	const std::vector<point> pinned{{0, 1, 0, 1, true}, {60, 1, 60, 2, true}, {90, 1, 90, 3, true}, {120, 1, 120, 3}};
	check(eviction_choice(pinned, 2, 1) == 2u); // only pinned middles left: still the closest pair
	check(!eviction_choice(std::vector<point>{{0, 1}, {60, 1}}, 2, 1));
}

PBD_TEST(PbdReplayRewind, StepsAddUpFromThePendingTargetAndStayInTheMatch)
{
	check(step_frames == 60 * 5);
	check(step_target(1000, -static_cast<s32>(step_frames), 5000) == 700);
	check(step_target(100, -static_cast<s32>(step_frames), 5000) == 0);
	check(step_target(4900, static_cast<s32>(step_frames), 5000) == 5000);
	check(step_target(1300, -static_cast<s32>(step_frames), 5000) == 1000);
	check(step_target(1000, -static_cast<s32>(step_frames), 5000) == 700); // a second press from the pending 1000
	check(step_target(1000, static_cast<s32>(step_frames), 5000) == 1300);
	check(step_target(1300, static_cast<s32>(step_frames), 5000) == 1600); // a second press from the pending 1300
}

PBD_TEST(PbdReplayRewind, ReconstructedRoundsKeepTheirRecordedTimeOnMonotoneBoundaries)
{
	check(recorded_frame(120, 100, 20) == 0);
	check(recorded_frame(150, 100, 20) == 30);
	check(recorded_frame(50, 100, 20) == 0, "before the recording's first input");
	check(recorded_frame(50, ~0u, 20) == 0, "the recording has not begun");
}

PBD_TEST(PbdReplayRewind, BackStepsUseAnEarlierCheckpointWithoutFallingForward)
{
	const std::vector<point> points{{100, 1, 0, 1, true}, {160, 1, 60, 1}, {220, 1, 120, 1}};
	// Paused at 61: target 60. The bridge executes once, so restoring 60 would land at 61 again.
	const auto target = step_target(61, -1, 500);
	check(target == 60 && restore_choice(points, 1, target, true) == 0u);
	check(restore_choice(points, 1, 61, true) == 1u);
	const std::vector<point> later{{300, 1, 200, 1}};
	check(!restore_choice(later, 1, 199, true));
	check(restore_choice(later, 1, 199) == 0u);
}

PBD_TEST(PbdReplayRewind, FiveSecondsBackCanPauseOnACheckpoint)
{
	const std::vector<point> points{{240, 1, 240, 1}, {300, 1, 300, 1}};
	const auto target = step_target(600, -static_cast<s32>(step_frames), 600);
	check(target == 300 && restore_choice(points, 1, target) == 0u);
	check(restore_choice(points, 1, target + 1) == 1u);
	const std::vector<point> earliest{points.back()};
	check(restore_choice(earliest, 1, target) == 0u && !restore_choice(earliest, 1, target, true));
}

PBD_TEST(PbdReplayRewind, ReturningToARoundLeavesItsOpeningInputAvailable)
{
	constexpr u32 fight = 2947;
	const point pin{3947, 1, fight, 2, true};
	const point before{3840, 1, 2840, 1}, after{4007, 1, 3007, 2};
	for (const auto& points : {std::vector<point>{before, pin, after}, std::vector<point>{before, after}})
	{
		const auto choice = restore_choice(points, 1, fight, false, 2);
		check(choice);
		u32 next = points[*choice].frame + 1; // the bridge ran the checkpoint input
		while (next < fight && !pbd::replay_viewer::seek_finished(1, fight, 1, true, next))
			++next;
		check(next == fight && pbd::replay_viewer::round_forward_finished(1, 2, 1, true, 2, true));
	}
	const std::vector<point> fallback{{3840, 2, 2840, 1}, pin};
	check(restore_choice(fallback, 1, fight, false, 2) == 1u);
	check(!restore_choice(fallback, 1, fight, true, 2));
	check(restore_choice(fallback, 1, 0, false, 2) == 1u);
	// An ordinary frame seek still chooses the newest eligible image, including at zero.
	const std::vector<point> opening{{10, 1, 0, 1, true}, {11, 1, 0, 1}};
	check(restore_choice(opening, 1, 0) == 1u);
	check(restore_choice(opening, 1, 0, false, 1) == 0u);
}

PBD_TEST(PbdReplayRewind, WorkerCompressionRetainsExactPagesAndFirstWriteImages)
{
	using namespace pbd::replay_checkpoint;
	std::vector<std::uint8_t> pages(616 * 4096, 0), journal(97 * 4096, 0);
	for (std::size_t i = 0; i < pages.size(); i += 317)
		pages[i] = static_cast<std::uint8_t>(i >> 4);
	for (std::size_t i = 0; i < journal.size(); ++i)
		journal[i] = static_cast<std::uint8_t>((i / 4096) ^ (i & 31));
	const auto expected_pages = pages, expected_journal = journal;
	std::shared_ptr<image> sealed;
	{
		compressor worker;
		sealed = worker.submit(pages, journal);
		check(sealed && pages.empty() && journal.empty());
	} // Destruction drains pending work, even after the session discarded its checkpoint.
	sealed->wait();
	check(sealed->ready.load() && sealed->pages.packed && sealed->journal.packed);
	check(sealed->bytes() < expected_pages.size() + expected_journal.size());
	check(sealed->pages.expand(pages) && sealed->journal.expand(journal));
	check(pages == expected_pages && journal == expected_journal);
	sealed->pages.bytes.resize(3);
	check(!sealed->pages.expand(pages));
}

PBD_TEST(PbdReplayRewind, AFailedIndexAppendLeavesNoUnpairedImage)
{
	pbd::replay_checkpoint::page_journal before, newer;
	before.prepare();
	// Leave the bitmap and image storage ready. Only the address append needs to allocate.
	std::vector<std::uint32_t>{}.swap(before.pages);
	newer.pages = {4096};
	newer.bytes.resize(4096, 5);
	bool failed = false;
	try
	{
		const pbd::test::failing_allocations fail;
		before.fold(newer);
	}
	catch (const std::bad_alloc&)
	{
		failed = true;
	}
	check(failed && before.bytes.empty() && before.pages.empty());
	before.fold(newer);
	check(before.pages == newer.pages && before.bytes == newer.bytes);
}

PBD_TEST(PbdReplayRewind, FoldingRejectsAnIncompletePageBeforeAppending)
{
	pbd::replay_checkpoint::page_journal before, newer;
	newer.pages = {0, 4096};
	newer.bytes.resize(8192, 5);
	before.fold(newer);
	check(!before.overflow && before.pages == newer.pages && before.bytes == newer.bytes);
	newer.bytes.pop_back();
	before.fold(newer);
	check(before.overflow && before.pages.size() == 2 && before.bytes.size() == 8192);
}

PBD_TEST(PbdReplayRewind, FailedPlanningCannotRestoreOrEvictFromAPrefix)
{
	const std::vector<point> held{{0, 1}, {60, 1}, {120, 1}, {180, 1}};
	const auto partial = plan_list<point>([&](auto& out)
		{
			out.assign(held.begin(), held.end() - 1);
			throw std::bad_alloc{};
		});
	check(!restore_choice(partial, 1, 0) && !eviction_choice(partial, 2, 1));
	const auto collect = [&](bool fail)
	{
		return plan_list<u32>([&](auto& list)
			{
				journal_coverage coverage;
				for (const auto& p : held)
				{
					if (fail && list.size() == 2)
						throw std::bad_alloc{};
					if (coverage.include(std::array{p.index}))
						list.push_back(p.index);
				}
			});
	};
	check(collect(true).empty());
	check(collect(false) == std::vector<u32>{0, 60, 120, 180}, "the same checkpoints remain usable");
}

PBD_TEST(PbdReplayRewind, RepeatedPageImagesDoNotRequireDecodingEveryCheckpoint)
{
	journal_coverage coverage;
	check(coverage.include(std::array<u32, 3>{1, 2, 3}));
	for (u32 checkpoint = 0; checkpoint < 180; ++checkpoint)
		check(!coverage.include(std::array<u32, 3>{3, 1, 2}));
	check(coverage.include(std::array<u32, 3>{2, 4, 5}));
	check(!coverage.include(std::array<u32, 3>{5, 4, 1}));
	check(coverage.seen.size() == 5);
}

PBD_TEST(PbdReplayRewind, HeldDirectionRepeats)
{
	using pbd::pad_bits::left, pbd::pad_bits::right;
	repeat r;
	check(r.poll(left, left, left | right, 1000) == left);
	check(r.poll(left, 0, left | right, 1000 + repeat_delay_ms - 1) == 0);
	check(r.poll(left, 0, left | right, 1000 + repeat_delay_ms) == left);
	check(r.poll(left, 0, left | right, 1000 + repeat_delay_ms + repeat_interval_ms) == left);
	check(r.poll(0, 0, left | right, 5000) == 0);
	check(r.poll(left, 0, left | right, 6000) == 0); // a release ends the hold; only a fresh press starts it again
	repeat clockless;
	check(clockless.poll(right, right, left | right, 0) == right);
	check(clockless.poll(right, 0, left | right, 0) == 0);
}
