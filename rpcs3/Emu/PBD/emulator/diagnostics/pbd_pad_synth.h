#pragma once

#include "util/types.hpp"

namespace pbd::pad_read
{
	// A diagnostic build's random input (PBD_PAD_SYNTH): replaces a real pad's digital words, and returns true, while it is on.
	bool synthesize_pad(u32 port, u16& digital1, u16& digital2);
} // namespace pbd::pad_read
