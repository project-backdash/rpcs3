#pragma once

#include "Emu/PBD/core/session/pbd_session_mode.h"

namespace pbd
{
	template <class System>
	bool desktop_pause(System& emu)
	{
		return !session_mode::active() && emu.Pause();
	}

	// The sysutil read count measures exit progress. Only the emulation generation identifies the game to resume.
	template <class System>
	void resume_for_exit(System& system, typename System::stop_counter_t generation)
	{
		system.CallFromMainThread([&system]
			{
				system.Resume();
			},
			generation);
	}

	// The picker and the confirmation dialog share one pause. A successful boot changes the generation.
	template <class System>
	struct picker_pause
	{
		System& system;
		const decltype(system.GetEmulationIdentifier()) generation;
		const bool paused;

		explicit picker_pause(System& emu, bool picking = true)
			: system(emu), generation(emu.GetEmulationIdentifier()), paused(picking && emu.IsRunning() && desktop_pause(emu))
		{
		}

		picker_pause(const picker_pause&) = delete;
		picker_pause& operator=(const picker_pause&) = delete;

		~picker_pause()
		{
			if (paused && generation == system.GetEmulationIdentifier() && system.IsPaused())
				system.Resume();
		}
	};
} // namespace pbd
