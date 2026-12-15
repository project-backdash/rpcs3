#include "Emu/PBD/core/session/pbd_freeze_rematch.h"
#include "Emu/PBD/core/session/pbd_freeze_probe.h"
#include <cassert>
#include <iostream>

int main()
{
	using namespace pbd::freeze_probe;
	rematch_stall off;
	assert(!off.take(true, true));
	for (const auto value : {"", "0", "true", "01"})
	{
		rematch_stall invalid(value);
		assert(!invalid.take(true, true));
	}
	rematch_stall on("1");
	assert(!on.take(false, true)); // Initial load or spectator.
	assert(!on.take(true, false)); // Replay or a nested native call.
	assert(on.take(true, true));
	assert(!on.take(true, true)); // One injection per process, including later resident sets.
	static_assert(rematch_stall::milliseconds == 6000);
	const std::uint64_t last = 1'000'000;
	unsigned captures = 0;
	bool dumped = false;
	for (std::uint64_t elapsed_ms = 0; elapsed_ms <= rematch_stall::milliseconds; elapsed_ms += 10)
	{
		if (due(dumped, false, last, last + elapsed_ms * 1'000'000))
		{
			assert(elapsed_ms > 4000 && elapsed_ms < rematch_stall::milliseconds);
			dumped = true;
			++captures;
		}
	}
	assert(captures == 1);
	std::cout << "default-off Rematch injection, one-shot, live-only; probe fires within simulated 6000 ms stall\n";
}
