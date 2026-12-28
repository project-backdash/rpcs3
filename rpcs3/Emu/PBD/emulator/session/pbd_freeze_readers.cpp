#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_freeze_readers.h"

namespace pbd::freeze_probe
{
	outside_ppu read_ppu_snapshot(const ppu_snapshot& snapshot)
	{
		outside_ppu out;
		out.available = true;
		out.state_flags = snapshot.state_flags;
		out.pc = snapshot.pc;
		out.lr = snapshot.lr;
		out.gpr = snapshot.gpr;
		out.call_args = snapshot.call_args;
		out.in_function = snapshot.current_function != nullptr;
		if (snapshot.current_function)
			out.current_function = snapshot.current_function;
		if (snapshot.last_function)
			out.last_function = snapshot.last_function;
		return out;
	}
} // namespace pbd::freeze_probe
