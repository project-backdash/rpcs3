#include "pbd_test.h"

#include "Emu/PBD/platform/windows/pbd_background_speed.h"

#include <cstdint>
#include <vector>

using pbd::test::check;

namespace speed = pbd::background_speed;

PBD_TEST(PbdBackgroundSpeed, TurnsOffBothThrottlings)
{
	check(speed::requests.size() == 2);
	check(speed::requests[0].control == speed::execution_speed && speed::requests[0].state == 0,
		"execution speed: controlled, and off for this process");
	check(speed::requests[1].control == speed::ignore_timer_resolution && speed::requests[1].state == 0,
		"the timer resolution the process asks for is kept when its window is not visible");
	check(speed::execution_speed == 0x1 && speed::ignore_timer_resolution == 0x4 && speed::state_version == 1);
}

PBD_TEST(PbdBackgroundSpeed, EachRequestIsMadeOnItsOwn)
{
	// Windows 10 refuses the timer flag (error 87), and refuses a request that carries it with execution speed.
	std::vector<std::uint32_t> controls;
	const auto errors = speed::apply([&](std::uint32_t control, std::uint32_t state) -> std::uint32_t
		{
			check(state == 0);
			controls.push_back(control);
			return control == speed::ignore_timer_resolution ? 87 : 0;
		});
	check(controls == std::vector<std::uint32_t>{speed::execution_speed, speed::ignore_timer_resolution}, "one flag per request");
	check(errors[0] == 0, "a refused timer request leaves execution speed off");
	check(errors[1] == 87);
}

#ifdef _WIN32
PBD_TEST(PbdBackgroundSpeed, WindowsTakesTheExecutionSpeedRequest)
{
	// Every Windows the emulator supports has execution-speed throttling (Windows 10 1709 and later).
	const auto errors = speed::keep_full_speed();
	check(errors[0] == 0, "execution-speed throttling is off for this process");
	check(errors[1] == 0 || errors[1] == ERROR_INVALID_PARAMETER, "only a Windows without the timer flag refuses it");
}
#endif
