#pragma once

#include <cstdlib>

namespace pbd::fuzz
{
	// What must hold for every input. A target has no test to fail, so it ends the process, which the fuzzer reports.
	inline void require(bool holds)
	{
		if (!holds)
			std::abort();
	}
} // namespace pbd::fuzz
