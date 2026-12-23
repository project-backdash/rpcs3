#pragma once

// Keeps the game at full speed while its window is in the background, minimized or covered, as when a stream or another
// program has the focus. Windows may run a process whose windows are not in front with power throttling (lower clocks,
// efficiency cores), and Windows 11 ignores the timer resolution such a process asked for, so every frame limiter sleep
// rounds up to the default 15.6 ms tick and the game falls below 60. The process opts out of both at startup.
//
// Each opt-out is its own request: a Windows version that does not know one refuses only that one (Windows 10 has no
// timer-resolution throttling to opt out of).

#include <array>
#include <cstddef>
#include <cstdint>

namespace pbd::background_speed
{
	// PROCESS_POWER_THROTTLING_STATE's version and control flags (processthreadsapi.h), kept here so the requests can be
	// checked on every platform.
	inline constexpr std::uint32_t state_version = 1;
	inline constexpr std::uint32_t execution_speed = 0x1, ignore_timer_resolution = 0x4;

	struct request
	{
		std::uint32_t control, state;
		const char* name;
	};
	// A control flag with its state flag clear turns that throttling off for this process.
	inline constexpr std::array<request, 2> requests{{
		{execution_speed, 0, "execution speed"},
		{ignore_timer_resolution, 0, "timer resolution"},
	}};

	// Makes every request with `set(control, state)`, which returns 0 or the error that refused it; returns each result.
	template <typename Set>
	std::array<std::uint32_t, requests.size()> apply(Set&& set)
	{
		std::array<std::uint32_t, requests.size()> errors{};
		for (std::size_t i = 0; i < requests.size(); ++i)
			errors[i] = set(requests[i].control, requests[i].state);
		return errors;
	}
} // namespace pbd::background_speed

#ifdef _WIN32
#include <windows.h>

namespace pbd::background_speed
{
	static_assert(state_version == PROCESS_POWER_THROTTLING_CURRENT_VERSION);
	static_assert(execution_speed == PROCESS_POWER_THROTTLING_EXECUTION_SPEED);
#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
	static_assert(ignore_timer_resolution == PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION);
#endif

	inline std::array<std::uint32_t, requests.size()> keep_full_speed() noexcept
	{
		return apply([](std::uint32_t control, std::uint32_t state) -> std::uint32_t
			{
				PROCESS_POWER_THROTTLING_STATE value{};
				value.Version = state_version;
				value.ControlMask = control;
				value.StateMask = state;
				return SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &value, sizeof(value)) ? 0 : GetLastError();
			});
	}
} // namespace pbd::background_speed
#endif
