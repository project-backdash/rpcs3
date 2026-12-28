#pragma once

#include <cstdint>

#ifdef _WIN32
#include <windows.h>
#endif

namespace pbd
{
	// A process exit is independent of GUI responsiveness. Linux pins its identity with a pidfd.
	class process_watch
	{
	public:
#ifdef _WIN32
		HANDLE value = nullptr;
#elif defined(__linux__)
		int value = -1;
#endif
		process_watch() = default;
		process_watch(const process_watch&) = delete;
		process_watch& operator=(const process_watch&) = delete;
		~process_watch()
		{
			close();
		}

		bool open(std::uint32_t pid);
		bool ended() const;
		void close();
	};
} // namespace pbd
