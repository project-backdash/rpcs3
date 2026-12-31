#pragma once

#include "Emu/Cell/Modules/pbd_pad_read.h"
#include "Emu/PBD/core/input/pbd_input_script.h"
#include "Emu/PBD/core/util/pbd_env.h"

namespace pbd::first_run_report
{
	// First-run setup: after every press, release or wait action, the menu state just before the next transition. The
	// record goes to the verification report only; the input script alone decides what is pressed.
	void observe(const pbd::input_script_output& scripted);

	// A required report must be committed even when it records a refused capture.
	bool publish(const pbd::env::native_char* path, std::string_view text, u64 poll, bool capture_valid);

	// Bind a first-run save request to values read from guest memory at the exact final scripted poll. This record
	// deliberately does not claim that the asynchronous savestate write has completed, nor does it hash the resulting host
	// file: the launcher's setup adds both after RPCS3 reports "Saved savestate!". Absent, unreadable or wrong values leave
	// capture_valid false, and setup refuses the checkpoint. Only setup's first run names the output file.
	bool write(const pad_read::port_read& r, const pbd::input_script_output& scripted,
		const pbd::env::native_char* verification_path, const pbd::env::native_char* run_id_wide, const pbd::env::native_char* exe_sha_wide);
} // namespace pbd::first_run_report
