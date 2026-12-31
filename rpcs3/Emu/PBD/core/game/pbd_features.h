#pragma once

#include "Emu/PBD/core/game/pbd_executable_profile.h"

#include <string>

namespace pbd::features
{
	inline std::string describe(const executables::profile* loaded)
	{
		std::string out = R"({"schema":"pbd-features-1","features":[)";
		if (loaded)
			for (const auto name : loaded->features)
			{
				if (out.back() != '[')
					out += ',';
				out += '"';
				out += name;
				out += '"';
			}
		return out + "]}";
	}

	// The launcher asks about the shipped emulator before any game is booted.
	inline const auto answer = describe(&executables::retail);
} // namespace pbd::features
