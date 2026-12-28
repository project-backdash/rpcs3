#pragma once

#include "util/types.hpp"

namespace pbd::session_runtime
{
	// One word of host entropy for a choice only this PC makes; the stock generator is never touched.
	u32 host_random_word() noexcept;
} // namespace pbd::session_runtime
