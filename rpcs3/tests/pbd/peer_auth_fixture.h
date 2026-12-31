#pragma once

#include "Emu/PBD/core/peer/pbd_peer_auth.h"

namespace pbd::test
{
	// The key both ends of a test's authenticated link hold.
	inline peer_auth::key shared_test_key()
	{
		peer_auth::key result;
		result.fill(0x0b);
		return result;
	}
} // namespace pbd::test
