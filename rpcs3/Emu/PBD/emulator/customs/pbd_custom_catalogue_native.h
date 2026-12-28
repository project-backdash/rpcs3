#pragma once

#include "util/endian.hpp" // ELF.h takes the byte orders from the file that includes it.
#include "Loader/ELF.h"

namespace pbd::custom_catalogue
{
	// Runs before the executable is mapped. A boot from a checkpoint already has its memory by then.
	void load_at_boot(const ppu_exec_object& elf);
	// Setup's VS capture calls this with the game's main thread held at character select. It only reads the game's memory.
	void write_at_setup() noexcept;
	[[noreturn]] void reject_missing();
} // namespace pbd::custom_catalogue
