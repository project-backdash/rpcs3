#pragma once

#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::setup_capture
{
	pbd::json::json_value save_record(const retry_budget& attempts, std::string_view open_hle, std::string_view status);

	// The final acceptance or failure augments the existing verification object, which setup failure reports already retain.
	// Invalid input is left alone; the independent setup capture record still carries the failure.
	pbd::json::result<std::string> verification_with_save_record(std::string_view text, pbd::json::json_value record);
} // namespace pbd::setup_capture
