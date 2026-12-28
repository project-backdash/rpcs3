#pragma once

#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace pbd
{
	// Owns one handle of the system, a HANDLE on Windows and a file descriptor elsewhere, and closes it once.
	struct os_handle
	{
#ifdef _WIN32
		HANDLE value = nullptr;
#else
		int value = -1;
#endif
		os_handle() = default;
		explicit os_handle(decltype(value) opened) noexcept : value(opened) {}
		os_handle(os_handle&& other) noexcept
		{
			std::swap(value, other.value);
		}
		os_handle& operator=(os_handle&& other) noexcept
		{
			os_handle taken(std::move(other));
			std::swap(value, taken.value);
			return *this;
		}
		~os_handle()
		{
#ifdef _WIN32
			if (value && value != INVALID_HANDLE_VALUE)
				CloseHandle(value);
#else
			if (value >= 0)
				::close(value);
#endif
		}
	};
} // namespace pbd
