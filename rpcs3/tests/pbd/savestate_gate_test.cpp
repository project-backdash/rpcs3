#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_savestate_gate.h"

using pbd::test::check;

namespace
{
	// A save that stays in preparation for three waits, and what becomes of it then.
	struct save_in_preparation
	{
		bool taken = false;
		bool lock_free = true;
		int waits = 0;
		int locks = 0;

		bool enter()
		{
			return pbd::savestate_gate::enter([&]
				{
					return waits < 3;
				},
				[&]
				{
					return taken && waits >= 2;
				},
				[&]
				{
					++waits;
				},
				[&]
				{
					++locks;
					return lock_free;
				});
		}
	};
} // namespace

PBD_TEST(PbdSavestateGate, ARefusedSaveLetsTheWaitingCallGoOn)
{
	save_in_preparation save;
	check(save.enter());
	check(save.waits == 3 && save.locks == 1);
}

PBD_TEST(PbdSavestateGate, ATakenSaveStopsTheCallWithoutHoldingOffTheSave)
{
	save_in_preparation save{.taken = true};
	check(!save.enter());
	check(save.locks == 0);
}

PBD_TEST(PbdSavestateGate, ACallThatCannotHoldOffASaveIsRepeated)
{
	save_in_preparation save{.lock_free = false};
	check(!save.enter());
	check(save.locks == 1);
}
