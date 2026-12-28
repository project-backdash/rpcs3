#pragma once

// What the sources of the Windows game window share.

#include "util/logs.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

LOG_CHANNEL(game_host_log, "PBD Game Host");
