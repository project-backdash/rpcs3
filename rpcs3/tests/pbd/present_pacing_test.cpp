#include "pbd_test.h"

#include "Emu/PBD/emulator/display/pbd_present_pacing.h"
#include "Emu/PBD/core/display/pbd_display_rate.h"

#include <array>
#include <cstdint>

#if defined(PBD_DIAGNOSTIC_BUILD) && __has_include(<vulkan/vulkan.h>)
#include "Emu/RSX/VK/vkutils/pbd_present_wait.h"
#include "Emu/RSX/VK/vkutils/device_create.h"
#include <semaphore>
#endif

#if __has_include(<vulkan/vulkan.h>)
#include "Emu/RSX/VK/vkutils/device.h"
#include "Emu/RSX/VK/vkutils/shared.h"
#include <utility>
#endif

using pbd::test::check;

PBD_TEST(PbdPresentPacing, FramesLeaveOnASteadyGridThatFollowsThem)
{
	using pbd::present_pacing::cadence;
	cadence rhythm;
	constexpr std::uint32_t period = 16'683;
	constexpr std::uint64_t latest_time = ~std::uint64_t{0} / 2;
	const std::array<std::uint64_t, 4> jitter{0, 3'000, 1'000, 2'000};
	std::uint64_t base = 10'000'000, shown = 0, previous = 0;
	for (unsigned frame = 0; frame < 120; ++frame, base += period)
	{
		const std::uint64_t ready = base + jitter[frame % jitter.size()];
		shown = rhythm.target(ready, latest_time, period);
		check(shown >= ready, "a frame never leaves before it is ready");
		if (frame >= 8)
			check(shown - previous == period, "frames that vary by 3 ms still leave exactly one period apart");
		previous = shown;
	}
	check(shown - (base - period) <= 3'000 + cadence::margin_us + 1'000, "the grid sits just after the slowest recent frames");

	const std::uint64_t late = base + 9'000;
	check(rhythm.target(late, latest_time, period) == late, "a frame that missed its slot leaves at once");
	base += period;
	check(rhythm.target(base, base + 500, period) == base + 500, "and none is held past the latest time it may leave");

	base += 50 * period;
	const std::uint64_t after_pause = rhythm.target(base, latest_time, period);
	check(after_pause == base + cadence::margin_us, "after a pause the rhythm starts again at the next frame");
}

namespace
{
	// The game that is running, while this lives.
	struct running_game
	{
		const pbd::executables::profile* previous = pbd::supported_title::loaded();
		explicit running_game(std::string_view title)
		{
			pbd::supported_title::note_boot(pbd::executables::select(title, pbd::executables::executable_hash));
		}
		~running_game()
		{
			pbd::supported_title::note_boot(previous);
		}
	};
} // namespace

PBD_TEST(PbdPresentPacing, DisplayLimitNeverRunsBelowTheGame)
{
	const running_game game(pbd::supported_game::title_id);
	for (const double refresh : {0., 1., 20., 23.976, 24., 29.97, 30., 48., 50., 59., 59.94, 60.})
	{
		const double limit = pbd::display_rate::frame_limit(refresh);
		check(limit == 60., "a slow or unknown display keeps the game's 60 fps limit");
		check(static_cast<std::uint64_t>(1'000'000 / limit) == 16'666, "the flip limiter cannot add a longer frame period");
	}
}

PBD_TEST(PbdPresentPacing, DisplayLimitOfAnotherGameIsTheDisplaysRate)
{
	const running_game game("BLES00000");
	for (const double refresh : {20., 50., 59.94, 144.})
		check(pbd::display_rate::frame_limit(refresh) == refresh);
}

PBD_TEST(PbdPresentPacing, DisplayLimitKeepsFasterRefreshRates)
{
	const running_game game(pbd::supported_game::title_id);
	for (const double refresh : {60.001, 72., 90., 119.88, 120., 144., 165., 240.})
	{
		const double limit = pbd::display_rate::frame_limit(refresh);
		check(limit == refresh, "a faster display keeps its existing cap ahead of early present and grid pacing");
		check(static_cast<std::uint64_t>(1'000'000 / limit) <= 16'666);
	}
}

#if defined(PBD_DIAGNOSTIC_BUILD) && __has_include(<vulkan/vulkan.h>)
namespace pbd::present_wait
{
	struct tracer_fixture
	{
		static VKAPI_ATTR VkResult VKAPI_CALL shown(VkDevice, VkSwapchainKHR, u64, u64)
		{
			return VK_SUCCESS;
		}

		struct stalled_file
		{
			std::binary_semaphore entered{0}, resume{0}, finished{0};
			unsigned writes = 0;
			bool fail = false;

			u64 write_checked(const void*, u64 count)
			{
				if (++writes == 1)
				{
					entered.release();
					resume.acquire();
				}
				else
					finished.release();
				if (fail)
					throw std::bad_alloc{};
				return count - 1;
			}
		};

		static bool can_retire(bool fail)
		{
			stalled_file output;
			output.fail = fail;
			tracer trace;
			trace.m_wait = shown;
			trace.m_thread = std::thread([&]
				{
					trace.run(output);
					if (output.writes == 1)
						output.finished.release();
				});
			const auto chain = reinterpret_cast<VkSwapchainKHR>(std::uintptr_t{1});
			trace.presented(chain, trace.next_id());
			output.entered.acquire();
			// Never leave a broken implementation stuck behind its own output.
			if (!trace.m_mutex.try_lock())
			{
				output.resume.release();
				return false;
			}
			const bool left_driver = !trace.m_in_driver;
			trace.m_mutex.unlock();
			if (left_driver)
			{
				trace.presented(chain, trace.next_id());
				trace.retire(chain);
			}
			trace.presented(reinterpret_cast<VkSwapchainKHR>(std::uintptr_t{2}), trace.next_id());
			output.resume.release();
			output.finished.acquire();
			return left_driver && !trace.next_id() && output.writes == 1 && trace.m_frames.empty();
		}
	};
} // namespace pbd::present_wait

PBD_TEST(PbdPresentPacing, ASharedQueueAndTraceSurviveExclusiveRefusal)
{
	check(vk::queue_priorities.size() == 2 && vk::queue_priorities[0] == 0 && vk::queue_priorities[1] == 0);
	const char* names[]{"VK_KHR_present_id", "VK_KHR_present_wait", "VK_EXT_full_screen_exclusive"};
	VkDeviceCreateInfo info{};
	info.ppEnabledExtensionNames = names;
	info.enabledExtensionCount = 3;
	VkDevice device{};
	unsigned calls = 0;
	const auto result = vk::create_logical_device({}, info, device, [&](auto, const VkDeviceCreateInfo* request, auto, auto)
		{
			check(request->ppEnabledExtensionNames == names);
			check(request->enabledExtensionCount == 3 - calls++);
			return calls == 1 ? VK_ERROR_EXTENSION_NOT_PRESENT : VK_SUCCESS;
		});
	check(result.dropped_exclusive && result.result == VK_SUCCESS && calls == 2);
}

PBD_TEST(PbdPresentPacing, AStalledTraceLeavesPresentationAndRetirementFree)
{
	check(pbd::present_wait::tracer_fixture::can_retire(false), "only tracing stops after a short timing record");
	check(pbd::present_wait::tracer_fixture::can_retire(true));
}
#endif

#if __has_include(<vulkan/vulkan.h>)
PBD_TEST(PbdPresentPacing, MemoryRefusedForAnOptionalPictureKeepsTheDevice)
{
	vk::render_device device;
	auto* const previous = std::exchange(vk::g_render_device, &device);
	for (const auto refused : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY})
	{
		const vk::optional_allocations optional;
		check(!optional.refused());
		CHECK_RESULT(refused);
		check(optional.refused() && !device.is_lost());
	}
	{
		const vk::optional_allocations optional;
		check(vk::die_with_error(VK_ERROR_INITIALIZATION_FAILED) && device.is_lost() && !optional.refused(), "any other failure still ends the use of the device");
	}
	vk::g_render_device = previous;
}
#endif
