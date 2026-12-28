#pragma once

#include "Emu/Cell/Modules/pbd_pad_read.h"

namespace pbd::pad_read
{
	// Whether both game ports are connected virtual (LDD) pads.
	bool virtual_pads(const port_read& r);

	// Explicit diagnostic override. Device connection/error behavior is retained;
	// system input interception pauses the input script. Background focus does not. True when a script wrote the record.
	bool scripted_input(const port_read& r);
} // namespace pbd::pad_read
