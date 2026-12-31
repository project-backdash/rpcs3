#pragma once

#include "Emu/PBD/core/util/pbd_file_host.h"

namespace pbd::file_host
{
	// The new name is already visible. Only background saves promise to persist it.
	template <class Sync>
	bool directory_saved(kept_through through, Sync sync)
	{
		return through != kept_through::power_loss || sync();
	}
}
