#pragma once

#include <shared_mutex>

namespace pbd::freeze_probe
{
	inline constexpr const char* lock_busy = "unavailable: lock busy\n";

	// A frozen owner may never release its lock; diagnostic readers make exactly one attempt.
	template <typename Mutex>
	auto try_reader(Mutex& mutex)
	{
		return std::shared_lock<Mutex>(mutex, std::try_to_lock);
	}
} // namespace pbd::freeze_probe
