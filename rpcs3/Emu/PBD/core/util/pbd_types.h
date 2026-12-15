#pragma once

// Upstream's unsigned maximum constant intentionally initializes an unsigned value from -1.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4245)
#endif
#include "util/types.hpp"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
