#pragma once

#include "Emu/PBD/core/session/pbd_setup_capture.h"

namespace pbd::setup_capture
{
	// Preparation can fail without running the emulator's after-stop callback.
	template <class Evidence, class Clear>
	bool finish_probe(Evidence& evidence, bool saved, Clear clear)
	{
		const bool cleared = clear();
		const std::string_view row = saved ? R"({"event":"probe_saved","success":true})" "\n" :
		                                    R"({"event":"probe_saved","success":false})" "\n";
		const bool written = evidence.write_checked(row.data(), row.size()) == row.size();
		return evidence.close_checked() && written && cleared;
	}
}
