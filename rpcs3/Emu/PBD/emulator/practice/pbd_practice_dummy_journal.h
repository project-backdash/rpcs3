#pragma once

// The rows that say in the session's log what Practice's dummy did, one function for each event. They change nothing.

#include "Emu/PBD/emulator/practice/pbd_practice_dummy_state.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"

#include <string>

namespace pbd::session_runtime::dummy_journal
{
	struct restart_facts
	{
		u32 to, pass, position_before;
	};

	std::string all_at_frequency_zero(u32 index, bool movement_alone);
	std::string play_started(const practice_dummy& dummy, u32 index, pbd::practice::movement::preset movement, pbd::practice::training_mode mode);
	std::string restarted(const practice_dummy& dummy, u32 index, const restart_facts& restart);
	std::string routine_ended(u32 index, const char* reason, u32 slot);
	std::string play_stopped(u32 index, const char* reason);
	std::string record_started(const practice_dummy& dummy, u32 index);
	std::string record_armed(const practice_dummy& dummy, u32 index);
	std::string record_stopped(const practice_dummy& dummy, u32 index, const char* reason);
	std::string record_accepted(const practice_dummy_slot& slot, u32 index, u32 number);
	std::string cycle_started(const practice_dummy& dummy, u32 index, u32 interval, pbd::practice::movement::preset movement);
} // namespace pbd::session_runtime::dummy_journal
