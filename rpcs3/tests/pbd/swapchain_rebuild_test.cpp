#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_swapchain_rebuild.h"
#include "Emu/RSX/VK/pbd_surface.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using pbd::swapchain_rebuild::outcome;
using pbd::swapchain_rebuild::acquisition;
using pbd::swapchain_rebuild::acquire_for_flip;
using pbd::test::check;

namespace
{
	enum class result
	{
		success,
		suboptimal,
		out_of_date,
		surface_lost,
		timeout,
		not_ready
	};

	// The renderer's use of the rule (VKPresent.cpp). Each flip rebuilds first when a rebuild is flagged, or when the window's
	// size differs from the swapchain's on a driver that polls it; it then acquires an image and presents it, and each
	// result can flag a rebuild for the next flip.
	struct renderer
	{
		pbd::swapchain_rebuild::rule rebuilds;
		bool polls_size = true; // AMD and Intel; NVIDIA reports window changes itself and is never polled
		bool should_rebuild = false, unavailable = false;
		std::uint32_t width = 1280, height = 720, monitor = 1;                      // what the swapchain was made for
		std::uint32_t window_width = 1280, window_height = 720, window_monitor = 1; // the window now
		int made = 0, held_warnings = 0;

		bool window_changed() const
		{
			return window_width != width || window_height != height || window_monitor != monitor;
		}

		void suboptimal()
		{
			const bool follow = rebuilds.suboptimal();
			if (follow || window_changed())
				should_rebuild = true;
			else if (rebuilds.report_held())
				++held_warnings;
		}

		void rebuild()
		{
			rebuilds.rebuilding(should_rebuild && !unavailable, !window_changed());
			width = window_width;
			height = window_height;
			monitor = window_monitor;
			should_rebuild = unavailable = false;
			++made;
		}

		std::string_view flip(result acquire, result present, bool source = true)
		{
			if (polls_size && (window_width != width || window_height != height))
				unavailable = true;
			if (unavailable || should_rebuild)
				rebuild();

			const auto picture = acquire_for_flip(false, false, [] { return 0ull; },
				[&](std::uint64_t)
				{
					if (acquire == result::out_of_date)
						return acquisition::lost;
					if (acquire == result::suboptimal)
						suboptimal();
					return acquisition::ready;
				}, [] {},
				[&]
				{
					unavailable = true;
					rebuild();
					acquire = result::success;
					return acquisition::ready;
				});
			check(picture == acquisition::ready);

			if (present == result::suboptimal)
				suboptimal();
			else if (present == result::out_of_date || present == result::surface_lost)
				unavailable = true;
			rebuilds.presented(present == result::success);
			return pbd::swapchain_rebuild::present_disposition(present == result::success || present == result::suboptimal, source);
		}

		void flips(int count, result acquire, result present)
		{
			for (int i = 0; i < count; ++i)
				flip(acquire, present);
		}

		void flips(int count, result present)
		{
			flips(count, result::success, present);
		}
	};

	// A driver that keeps Vulkan's rules for oldSwapchain, for create_replacing. Swapchains are numbered from 1; 0 is none.
	struct driver
	{
		bool refuses_exclusive = false, refuses_all = false;
		int next = 1;
		std::vector<int> alive, retired;
		std::vector<std::string> calls;
		bool broke_a_rule = false;

		static bool has(const std::vector<int>& list, int swapchain)
		{
			return std::find(list.begin(), list.end(), swapchain) != list.end();
		}

		// A swapchain made earlier, the one being replaced.
		int existing()
		{
			alive.push_back(next);
			return next++;
		}

		bool create(bool exclusive, int old)
		{
			calls.push_back(std::string(exclusive ? "create exclusive" : "create") + " old " + std::to_string(old));
			// oldSwapchain is none or a live swapchain not yet retired, and the call retires it whether or not it succeeds.
			if (old && (!has(alive, old) || has(retired, old)))
				broke_a_rule = true;
			if (old)
				retired.push_back(old);
			// Stricter than Vulkan, which counts only a swapchain that is not retired: a window that still has a swapchain
			// other than oldSwapchain, retired or not, is in use, as a driver or layer may treat it.
			for (int swapchain : alive)
				if (swapchain != old)
					return false;
			if (refuses_all || (exclusive && refuses_exclusive))
				return false;
			alive.push_back(next++);
			return true;
		}

		void destroy(int swapchain)
		{
			calls.push_back("destroy " + std::to_string(swapchain));
			if (!has(alive, swapchain))
				broke_a_rule = true;
			std::erase(alive, swapchain);
		}

		bool make(int old, bool exclusive)
		{
			const auto create_one = [this](bool with_exclusive, int replaced)
			{
				return create(with_exclusive, replaced);
			};
			const auto destroy_one = [this](int swapchain)
			{
				destroy(swapchain);
			};
			return pbd::swapchain_rebuild::create_replacing(old, exclusive, create_one, destroy_one);
		}
	};

} // namespace

PBD_TEST(PbdSwapchainRebuild, ASourceImageCannotTurnARejectedPresentIntoAnAcceptedOne)
{
	renderer r;
	check(r.flip(result::success, result::out_of_date) == "present_queue_rejected" && r.unavailable);
	check(r.flip(result::success, result::surface_lost) == "present_queue_rejected" && r.unavailable);
	check(r.flip(result::success, result::out_of_date, false) == "present_queue_rejected_no_source_image");
	check(r.flip(result::success, result::success, false) == "present_queue_accepted_no_source_image");
	check(r.flip(result::success, result::suboptimal) == "present_queue_accepted" && !r.unavailable);
	check(r.flip(result::success, result::success) == "present_queue_accepted");
}

PBD_TEST(PbdSwapchainRebuild, SameWindowSuboptimalRebuildsTwiceThenKeepsTheSwapchain)
{
	renderer r;
	r.flips(200, result::suboptimal);
	check(r.made == 2, "two rebuilds for a driver that calls every new swapchain suboptimal");
	check(r.held_warnings == 1, "one warning that the swapchain is kept");

	renderer both;
	both.flips(200, result::suboptimal, result::suboptimal);
	check(both.made == 2, "an acquire and a present both suboptimal still count as one rebuild per flip");
	check(both.held_warnings == 1);
}

PBD_TEST(PbdSwapchainRebuild, ASuboptimalAcquireWithASuccessfulPresentIsHeldToo)
{
	renderer r;
	r.flips(200, result::suboptimal, result::success);
	check(r.made == 2, "the present's success does not undo the acquire's report");
	check(r.held_warnings == 1);
}

PBD_TEST(PbdSwapchainRebuild, AlternatingResultsAreHeldToo)
{
	// Each swapchain presents once successfully, then suboptimal.
	renderer r;
	for (int i = 0; i < 100; ++i)
	{
		r.flip(result::success, result::success);
		r.flip(result::success, result::suboptimal);
	}
	check(r.made == 2, "a single success between reports does not let them rebuild again");
	check(r.held_warnings == 1);

	// Acquire suboptimal and present success, then the reverse.
	renderer swapped;
	for (int i = 0; i < 100; ++i)
	{
		swapped.flip(result::suboptimal, result::success);
		swapped.flip(result::success, result::suboptimal);
	}
	check(swapped.made == 2);
}

PBD_TEST(PbdSwapchainRebuild, ARunOfCleanFramesLetsALaterReportRebuildAgain)
{
	renderer r;
	r.flips(20, result::suboptimal);
	check(r.made == 2);
	r.flips(pbd::swapchain_rebuild::clean_frames_to_follow_again - 1, result::success);
	r.flip(result::success, result::suboptimal);
	check(r.made == 2, "one frame short of the run: still held");
	r.flips(pbd::swapchain_rebuild::clean_frames_to_follow_again, result::success);
	r.flips(20, result::suboptimal);
	check(r.made == 4, "after a full run a report is followed twice again");
	check(r.held_warnings == 2, "and its warning is given again");

	// A frame whose acquire was suboptimal is not clean even when its present succeeded.
	renderer acquire;
	acquire.flips(20, result::suboptimal);
	for (std::uint32_t i = 0; i < 3 * pbd::swapchain_rebuild::clean_frames_to_follow_again; ++i)
		acquire.flip(i % 30 == 0 ? result::suboptimal : result::success, result::success);
	acquire.flips(20, result::suboptimal);
	check(acquire.made == 2);
}

PBD_TEST(PbdSwapchainRebuild, ASizeChangeRebuildsAndStartsTheCountAgain)
{
	renderer r;
	r.flips(20, result::suboptimal);
	check(r.made == 2);
	r.window_width = 1920;
	r.window_height = 1080;
	r.flip(result::success, result::suboptimal);
	check(r.made == 3, "the new size is always rebuilt for");
	check(r.rebuilds.same_window_rebuilds() == 0);
	r.flips(20, result::suboptimal);
	check(r.made == 5, "a suboptimal report at the new size is followed twice again");
	check(r.held_warnings == 2, "the warning is given again for the new size");
}

PBD_TEST(PbdSwapchainRebuild, ADriverThatIsNeverPolledStillRebuildsForAChangedWindow)
{
	// Without the size poll only the driver's report says the window changed; a held swapchain still follows it.
	renderer r;
	r.polls_size = false;
	r.flips(20, result::suboptimal);
	check(r.made == 2);
	r.window_width = 1920;
	r.window_height = 1080;
	r.flip(result::success, result::suboptimal);
	r.flip(result::success, result::success);
	check(r.made == 3 && r.width == 1920 && r.height == 1080, "rebuilt for the new size");
	check(r.rebuilds.same_window_rebuilds() == 0);

	// The same for the window moved to another monitor of the same size, through an acquire report.
	r.flips(20, result::suboptimal);
	check(r.made == 5);
	r.window_monitor = 2;
	r.flip(result::suboptimal, result::success);
	r.flip(result::success, result::success);
	check(r.made == 6 && r.monitor == 2, "rebuilt for the new monitor");
	check(r.rebuilds.same_window_rebuilds() == 0);

	// A changed window the driver never reports is left alone, as before.
	renderer quiet;
	quiet.polls_size = false;
	quiet.window_width = 1920;
	quiet.flips(20, result::success);
	check(quiet.made == 0);
}

PBD_TEST(PbdSwapchainRebuild, OnlyAnAcquiredImageReachesFrameCleanup)
{
	constexpr auto empty = UINT32_MAX;
	for (const auto failure : {result::out_of_date, result::surface_lost, result::timeout, result::not_ready})
	{
		auto image = empty;
		const auto acquire = [&](result status)
		{
			return pbd::swapchain_rebuild::acquire_image(image, result::success, result::suboptimal,
				[&](std::uint32_t* index)
				{
					*index = 0;
					return status;
				});
		};
		check(acquire(failure) == failure);
		check(image == empty, "the rebuild drain must skip this frame without a swap command buffer");
		if (failure == result::out_of_date || failure == result::surface_lost)
		{
			driver d;
			check(d.make(d.existing(), false));
		}
		check(acquire(result::suboptimal) == result::suboptimal && image == 0);
		image = empty;
		check(acquire(result::success) == result::success && image == 0);
	}
}

PBD_TEST(PbdSwapchainRebuild, OutOfDateAndUnavailableAreNeverHeldBack)
{
	renderer r;
	r.flips(50, result::out_of_date);
	check(r.made == 49, "every out-of-date swapchain is rebuilt on the next flip");
	check(r.held_warnings == 0);

	renderer acquire;
	acquire.flips(50, result::out_of_date, result::success);
	check(acquire.made == 50, "every out-of-date acquire is rebuilt at once");

	// Out of date while suboptimal reports are held: still rebuilt, and the count starts again.
	renderer held;
	held.flips(20, result::suboptimal);
	check(held.made == 2);
	held.flip(result::success, result::out_of_date);
	held.flip(result::success, result::suboptimal);
	check(held.made == 3);
	held.flip(result::success, result::suboptimal);
	check(held.made == 4, "a report after the out-of-date rebuild is followed again");

	// The rule itself: a rebuild for anything but a suboptimal report alone never counts toward holding.
	pbd::swapchain_rebuild::rule rule;
	rule.rebuilding(true, true);
	rule.rebuilding(true, true);
	check(!rule.suboptimal());
	rule.rebuilding(false, true);
	check(rule.same_window_rebuilds() == 0 && rule.suboptimal());
	rule.rebuilding(true, false);
	check(rule.same_window_rebuilds() == 0, "a suboptimal rebuild for a changed window does not count");
}

PBD_TEST(PbdSwapchainRebuild, AReplacementThatAlsoLosesItsSurfaceYieldsToTheNextFlip)
{
	bool stopped = false;
	int made = 0, acquired = 0;
	const auto flip = [&](bool stop_on_create)
	{
		const auto create = [&]
		{
			++made;
			stopped = stop_on_create;
			return outcome::ready;
		};
		const auto stopping = [&]
		{
			return stopped;
		};
		const auto picture = acquire_for_flip(false, false, [] { return 0ull; },
			[&](std::uint64_t)
			{
				++acquired;
				check(acquired < 6, "a flip must yield even when every replacement succeeds");
				return acquisition::lost;
			}, [] {},
			[&]
			{
				return pbd::swapchain_rebuild::rebuild_for_flip(create, stopping, [] {}) ? acquisition::ready : acquisition::stopped;
			});
		check(picture == (stop_on_create ? acquisition::stopped : acquisition::unavailable));
	};
	flip(false);
	check(made == 1 && acquired == 2, "the second loss stays pending");
	flip(true);
	check(made == 2 && acquired == 3, "no acquire after shutdown during a successful replacement");
}

PBD_TEST(PbdSwapchainRebuild, StatusLinesAreTheFirstEightThenEveryHundredth)
{
	std::vector<std::uint64_t> logged;
	for (std::uint64_t count = 0; count <= 1000; ++count)
		if (pbd::swapchain_rebuild::log_status(count))
			logged.push_back(count);
	const std::vector<std::uint64_t> expected{1, 2, 3, 4, 5, 6, 7, 8, 100, 200, 300, 400, 500, 600, 700, 800, 900, 1000};
	check(logged == expected);
}

PBD_TEST(PbdSwapchainCreate, ANewSwapchainReplacesTheOldOneWhichIsThenDestroyed)
{
	driver d;
	const int old = d.existing();
	check(d.make(old, true));
	check(d.calls == std::vector<std::string>{"create exclusive old 1", "destroy 1"});
	check(d.alive == std::vector<int>{2} && !d.broke_a_rule);

	driver first;
	check(first.make(0, false), "the first swapchain replaces none");
	check(first.calls == std::vector<std::string>{"create old 0"});
	check(first.alive == std::vector<int>{1} && !first.broke_a_rule);
}

PBD_TEST(PbdSwapchainCreate, ARefusedExclusiveRequestIsAskedAgainWithoutItOnceTheRetiredSwapchainIsGone)
{
	driver d;
	d.refuses_exclusive = true;
	const int old = d.existing();
	check(d.make(old, true), "made without the full screen exclusive request");
	check(d.calls == std::vector<std::string>{"create exclusive old 1", "destroy 1", "create old 0"});
	check(d.alive == std::vector<int>{2} && !d.broke_a_rule);

	// Why: the refused call retired the old swapchain, so passing it again breaks the rules, and passing none while it is
	// still alive leaves the window in use for a driver that counts retired swapchains.
	driver again;
	again.refuses_exclusive = true;
	again.create(true, again.existing());
	again.create(false, 1);
	check(again.broke_a_rule);
	driver kept;
	kept.refuses_exclusive = true;
	kept.create(true, kept.existing());
	check(!kept.create(false, 0) && !kept.broke_a_rule, "refused as in use");

	driver first;
	first.refuses_exclusive = true;
	check(first.make(0, true));
	check(first.calls == std::vector<std::string>{"create exclusive old 0", "create old 0"});
	check(first.alive == std::vector<int>{1} && !first.broke_a_rule);
}

PBD_TEST(PbdSwapchainCreate, AFailureLeavesNoSwapchainAndTheNextAttemptStartsFromNothing)
{
	driver d;
	d.refuses_all = true;
	const int old = d.existing();
	check(!d.make(old, true));
	check(d.calls == std::vector<std::string>{"create exclusive old 1", "destroy 1", "create old 0"});
	check(d.alive.empty() && !d.broke_a_rule, "the retired swapchain is destroyed once and nothing is left");

	d.refuses_all = false;
	d.calls.clear();
	check(d.make(0, true), "the next attempt replaces none");
	check(d.calls == std::vector<std::string>{"create exclusive old 0"});
	check(d.alive == std::vector<int>{2} && !d.broke_a_rule);

	driver plain;
	plain.refuses_all = true;
	check(!plain.make(plain.existing(), false), "without the exclusive request there is no second call");
	check(plain.calls == std::vector<std::string>{"create old 1", "destroy 1"});
	check(plain.alive.empty() && !plain.broke_a_rule);
}

PBD_TEST(PbdSwapchainCreate, SurfaceLossDuringEitherModeQueryReturnsToRecreation)
{
	for (unsigned lost_at : {0u, 1u, 2u})
	{
		auto last = result::success;
		std::vector<result> checked;
		for (unsigned query = 0; query < 2; ++query)
		{
			const auto status = query == lost_at ? result::surface_lost : result::success;
			if (pbd::swapchain_rebuild::surface_lost(status, result::surface_lost, last, [&](auto value)
					{
						checked.push_back(value);
					}))
				break;
		}
		check(checked == std::vector<result>(lost_at, result::success));
		check(last == (lost_at == 2 ? result::success : result::surface_lost));
	}
}

PBD_TEST(PbdSwapchainRetries, ACompositorCanWithholdEveryImageAndThenRecover)
{
	using namespace pbd::swapchain_rebuild;
	for (unsigned frame = 0; frame <= 100; ++frame)
	{
		std::uint32_t image = ~0u;
		unsigned calls = 0;
		std::uint64_t now = 5'000;
		const auto wait = image_wait_us(frame != 0);
		const auto acquire = [&](std::uint32_t* out)
		{
			++calls;
			now += 1'000;
			*out = 1;
			return frame == 100 ? result::success : frame % 2 ? result::not_ready :
			                                                    result::timeout;
		};
		const auto picture = acquire_for_flip(false, frame != 0, [&] { return now; },
			[&](std::uint64_t timeout)
			{
				check(timeout == (calls ? 0 : wait));
				return acquire_image(image, result::success, result::suboptimal, acquire) == result::success ? acquisition::ready : acquisition::busy;
			}, [&] { check(image == ~0u); }, [] { return acquisition::unavailable; });
		check(picture == (frame == 100 ? acquisition::ready : acquisition::expired));
		check(frame == 100 ? calls == 1 && image == 1 : calls == wait / 1'000 && image == ~0u);
	}
}

PBD_TEST(PbdSwapchainRetries, AnImageThatIsFreeAMomentLaterIsStillShown)
{
	using namespace pbd::swapchain_rebuild;
	// Two images and no blocking wait: both are often in use when a flip asks.
	std::uint32_t image = ~0u;
	std::uint64_t now = 5'000;
	const auto acquire = [&](std::uint32_t* out)
	{
		*out = 1;
		return (now += 1'000) >= 20'000 ? result::success : result::not_ready;
	};
	const auto picture = acquire_for_flip(true, false, [&] { return now; },
		[&](std::uint64_t timeout)
		{
			check(!timeout);
			return acquire_image(image, result::success, result::suboptimal, acquire) == result::success ? acquisition::ready : acquisition::busy;
		}, [] {}, [] { return acquisition::unavailable; });
	check(picture == acquisition::ready && image == 1);
	// A blocking wait can use up the time by itself. Completed presents are still released once.
	flip blocked(400'000);
	check(blocked.remaining(455'000, image_wait_us(false)) == 45'000);
	check(blocked.poll_again(500'000, image_wait_us(false)));
	check(!blocked.poll_again(500'001, image_wait_us(false)));
	check(!blocked.remaining(500'001, image_wait_us(false)));
}

PBD_TEST(PbdSwapchainRetries, AReplacementSpendsTheSameImageBudget)
{
	std::uint64_t now = 0;
	std::vector<std::uint64_t> waits;
	unsigned polls = 0;
	const auto picture = acquire_for_flip(false, true, [&] { return now; },
		[&](std::uint64_t timeout)
		{
			waits.push_back(timeout);
			now += timeout;
			return waits.size() == 1u ? acquisition::lost : acquisition::busy;
		}, [&] { ++polls; }, [] { return acquisition::ready; });
	check(picture == acquisition::expired && polls == 1u);
	check(waits == std::vector<std::uint64_t>{2'000, 0, 0});
}

PBD_TEST(PbdSwapchainRetries, TenRefusalsStillLeaveAFrameForSubmission)
{
	using namespace pbd::swapchain_rebuild;
	unsigned tries = 0, restores = 0;
	bool stopped = false, frame = true, visible = false;
	const auto run = [&]
	{
		return rebuild_for_flip([&]
			{
				frame = visible = ++tries > 10;
				return visible ? outcome::ready : outcome::refused;
			},
			[&]
			{
				return stopped;
			},
			[&]
			{
				++restores;
				frame = true;
			});
	};
	for (unsigned i = 1; i <= 10; ++i)
		check(run() && frame && !visible && tries == i && restores == i);
	check(run() && frame && visible && tries == 11 && restores == 10);
	stopped = true;
	check(!run() && tries == 11 && restores == 10);
}

PBD_TEST(PbdSwapchainRetries, AnOversizedWindowKeepsAFrameAndCanPresentWhenItFits)
{
	using namespace pbd::swapchain_rebuild;
	for (const bool retained : {true, false})
	{
		unsigned polls = 0, waits = 0, creates = 0;
		bool frame = retained;
		const auto attempt = [&]
		{
			const auto width = ++polls <= 10 ? 1921u : 1920u;
			const bool pending = extent_pending(width, 1080, 1920, 1080, ~0u, ~0u);
			return rebuild_for_extent(pending, frame, [&]
				{
					if (pending)
						return without_picture(frame, [&]
							{
								frame = true;
							});
					++creates;
					frame = true;
					return outcome::ready;
				});
		};
		do
		{
			check(rebuild_for_flip(attempt, []
				{
					return false;
				},
				[&]
				{
					++waits;
				}));
			check(frame);
		} while (!creates && polls <= 10);
		check(polls == 11 && creates == 1 && !waits, "a window that cannot be shown to was waited for");
	}
	check(extent_pending(640, 481, 640, 480, 640, 480));
	check(extent_pending(640, 480, 640, 480, 0, 0));
	check(rebuild_for_extent(false, true, []
			  {
				  return outcome::refused;
			  }) == outcome::refused);
}

PBD_TEST(PbdSwapchainRetries, AWindowMinimizedAfterARefusalEndsTheWaitWithAFrame)
{
	using namespace pbd::swapchain_rebuild;
	bool frame = false;
	unsigned made = 0, attempts = 0;
	const auto restore = [&]
	{
		++made;
		frame = true;
	};
	// The driver refuses once, which leaves no frame; the window is minimized before the next try.
	const auto attempt = [&]
	{
		return ++attempts == 1 ? outcome::refused : without_picture(frame, restore);
	};
	const auto stopped = [] { return false; };
	check(rebuild_for_flip(attempt, stopped, restore) && frame && made == 1 && attempts == 1);
	check(rebuild_for_flip(attempt, stopped, restore) && frame && made == 1 && attempts == 2);
	check(without_picture(frame, restore) == outcome::ready && made == 1, "a retained frame is not made again");
}

PBD_TEST(PbdSwapchainRetries, AStoppingEmulatorEndsTheAttempts)
{
	unsigned calls = 0;
	const auto attempt = [&] { ++calls; return outcome::refused; };
	const auto restore = [] { check(false); };
	check(!pbd::swapchain_rebuild::rebuild_for_flip(attempt, [] { return true; }, restore) && !calls);
	check(!pbd::swapchain_rebuild::rebuild_for_flip(attempt, [&] { return calls != 0; }, restore) && calls == 1);
}

PBD_TEST(PbdSwapchainCreate, OnlyACompleteImageListCanBePresented)
{
	for (unsigned fault = 0; fault <= 5; ++fault)
	{
		const auto images = pbd::swapchain_rebuild::images<unsigned>([&](std::uint32_t* count, unsigned* out)
			{
				if (!out)
				{
					*count = fault == 2 ? 0 : 2;
					return fault != 1;
				}
				if (fault == 3)
					return false;
				out[0] = 1;
				out[1] = fault == 4 ? 0 : 2;
				if (fault == 5)
					--*count;
				return true;
			});
		check(fault ? images.empty() : images == std::vector<unsigned>{1, 2});
	}
}

// One thread draws a frame, asks for an image and then draws the next frame. The game waits for that thread, so its draw time and
// the wait for an image must fit in one vblank together, or a hidden window slows the match on both PCs.
PBD_TEST(PbdSwapchainRetries, AHiddenWindowLeavesTimeToDrawTheFrame)
{
	using namespace pbd::swapchain_rebuild;
	constexpr std::uint64_t vblank_us = 16'683;
	for (const std::uint64_t draw_us : {2'000u, 5'000u, 10'000u})
	{
		std::uint64_t now = 1'000'000;
		constexpr unsigned frames = 60;
		for (unsigned frame = 0; frame < frames; ++frame)
		{
			const std::uint64_t vblank = now + vblank_us;
			now += draw_us;
			// The driver spends its entire allowance on the first call. Later calls only poll.
			const auto picture = acquire_for_flip(false, true, [&] { return now; },
				[&](std::uint64_t timeout)
				{
					now += timeout ? timeout : 1;
					return acquisition::busy;
				}, [] {}, [] { return acquisition::unavailable; });
			check(picture == acquisition::expired);
			check(now <= vblank, "the frame ended after its vblank: the game runs slower while its window is hidden");
			now = vblank;
		}
	}
}

PBD_TEST(PbdSwapchainRebuild, FixedImagesSetTheDrawAreaInBothResizeDirections)
{
	struct size
	{
		unsigned width, height;
	};
	struct chain
	{
		size client, image;
		size get_image_extent() const { return image; }
	};
	const size small{1280, 720}, large{1920, 1080};
	for (auto swapchain : {chain{small, large}, chain{large, small}})
	{
		const auto drawn = pbd::surface::render_size<size>(swapchain);
		check(drawn.width == swapchain.image.width && drawn.height == swapchain.image.height);
		check(swapchain.client.width != drawn.width && swapchain.client.height != drawn.height);
	}
}

PBD_TEST(PbdSwapchainRebuild, EachSurfaceGetsAPairItOffers)
{
	enum colour_format
	{
		any,
		bgra,
		rgba,
		half
	};
	enum colour_space
	{
		srgb,
		hdr
	};
	struct pair
	{
		colour_format format;
		colour_space colorSpace;
		bool operator==(const pair&) const = default;
	};
	const auto choose = [](std::vector<pair> offer)
	{
		return pbd::surface::choose_format(offer, pair{bgra, srgb}, any);
	};
	check(choose({{any, hdr}}) == pair{bgra, hdr}, "the format is left to the renderer");
	check(choose({{half, hdr}, {bgra, hdr}, {bgra, srgb}}) == pair{bgra, srgb}, "not the first entry's colour space");
	check(choose({{half, srgb}, {bgra, hdr}}) == pair{bgra, hdr}, "a pair the surface never offered is not made up");
	// The surface that replaces a lost one no longer has the preferred format.
	check(choose({{rgba, srgb}, {half, hdr}}) == pair{rgba, srgb});
}

PBD_TEST(PbdSwapchainRebuild, AShorterListDoesNotOfferImmediate)
{
	for (const bool complete : {false, true})
	{
		const auto modes = pbd::surface::offered<unsigned>([&](std::uint32_t* count, unsigned* values)
			{
				*count = values ? 2 : 3;
				if (!values)
					return true;
				values[0] = 2;
				values[1] = 1;
				return complete;
			});
		check(complete ? modes == std::vector<unsigned>{2, 1} : modes.empty());
	}
}
