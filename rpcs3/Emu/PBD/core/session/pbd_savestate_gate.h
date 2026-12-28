#pragma once

namespace pbd::savestate_gate
{
	// Whether the calling thread may go on with work that no savestate may be taken in. False: it stops for the save, and
	// repeats the call when the save is loaded.
	// A save that is being prepared can still be refused, and the game then runs on: nothing would repeat the call for a thread
	// that had already given up, so it waits until the save is refused or the thread is stopped for it.
	template <class SavePending, class ThreadStopped, class Wait, class HoldOffSaves>
	bool enter(SavePending&& save_pending, ThreadStopped&& thread_stopped, Wait&& wait, HoldOffSaves&& hold_off_saves)
	{
		while (save_pending() && !thread_stopped())
			wait();
		return !thread_stopped() && hold_off_saves();
	}
} // namespace pbd::savestate_gate
