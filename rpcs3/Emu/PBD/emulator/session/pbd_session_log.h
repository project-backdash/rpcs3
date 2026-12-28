#pragma once

#include "util/logs.hpp"

// The launcher waits for "update latch: Disabled" in the log, so the channel keeps the name of the session's first hook.
LOG_CHANNEL(pbd_session_log, "PBD update latch");
