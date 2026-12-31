#pragma once

#include "util/atomic.hpp"
#include "util/serialization.hpp"

namespace pbd
{
	// The saved exit channel retains its value. The last member of the group waits for this same value.
	template <typename Channel>
	void restore_spu_exit(const Channel& channel, atomic_t<u32>& last)
	{
		u32 status = 0;
		channel.try_read(status);
		last = status;
	}

	inline constexpr s32 spu_join_version = 2;

	// A group with a consumed join has the same run state and exit status as one still owed to a PPU.
	// Older saves have no cause between exit_status and the first thread flag. Never invent a wakeup.
	inline void serialize_spu_join(utils::serial& ar, atomic_t<u32>& cause, s32 version)
	{
		if (version >= spu_join_version)
			ar(cause);
		else
			cause = 0;
	}
} // namespace pbd
