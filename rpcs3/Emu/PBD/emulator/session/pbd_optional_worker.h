#pragma once

#include "Emu/PBD/core/util/pbd_exception_text.h"

namespace pbd
{
	// Only for work that the owner can skip or do itself. Keep setup and the worker body outside this handler.
	template <typename Start>
	bool start_optional_worker(Start&& start) noexcept
	{
		return try_optional(start);
	}
} // namespace pbd
