#pragma once

#include "Emu/PBD/core/game/pbd_executable_profile.h"
#include "util/endian.hpp"
#include "Loader/ELF.h"

#include <array>
#include <string>

namespace utils
{
	struct serial;
}

namespace pbd
{
	// One reading of RPCS3's usual identity. Virtual cache loads keep theirs on the module, not on the running game.
	struct loaded_image
	{
		std::array<u8, 20> digest;
		std::string patch_name;
		const executables::profile* profile;
		bool unknown_revision;
	};
	loaded_image identify_image(const ppu_exec_object& elf, std::string_view title);
} // namespace pbd

bool ppu_load_exec(const ppu_exec_object& elf, bool virtual_load, const std::string& path, const pbd::loaded_image& image,
	utils::serial* ar = nullptr);
