#pragma once

// The clip recorder's checks: a failed one throws with the source file and line, which the recorder logs.
#include "Utilities/StrFmt.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>

namespace pbd::clips
{
	inline std::string check_place(const std::source_location& call)
	{
		const std::string_view path = call.file_name();
		return fmt::format("%s:%u", path.substr(path.find_last_of("/\\") + 1), call.line());
	}

	inline void require(bool ok, std::source_location call = std::source_location::current())
	{
		if (!ok)
			throw std::runtime_error("Clip recorder check failed at " + check_place(call));
	}

	inline void check_codec(int result, std::source_location call = std::source_location::current())
	{
		if (result < 0)
			throw std::runtime_error(fmt::format("FFmpeg error %d at %s", result, check_place(call)));
	}

	// Only a running recorder owns shortcuts or publishes HUD state.
	template <class Start, class Publish>
	bool start_capture(Start start, Publish publish)
	{
		if (!pbd::try_optional(start))
			return false;
		publish();
		return true;
	}

	// Starts the first of `choices` that can be started and returns whether there was one. `start` throws for one that
	// cannot; `failed` runs inside that handler and clears what the attempt left behind.
	template <class Choices, class Start, class Failed>
	bool start_first(const Choices& choices, const Start& start, const Failed& failed)
	{
		for (const auto& choice : choices)
		{
			try
			{
				start(choice);
				return true;
			}
			catch (...)
			{
				failed();
			}
		}
		return false;
	}
} // namespace pbd::clips
