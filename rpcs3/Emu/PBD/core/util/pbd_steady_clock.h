#pragma once

#include <chrono>
#include <cstdint>

// The host's steady clock as the numbers that parts of the process hand to each other, and the time of day as the launcher counts it.
namespace pbd
{
	inline std::uint64_t steady_ms() noexcept
	{
		return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}
	inline std::uint64_t steady_us() noexcept
	{
		return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}
	inline std::uint64_t steady_ns() noexcept
	{
		return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}
	// Milliseconds since 1970, for the times the launcher sends.
	inline std::uint64_t unix_ms() noexcept
	{
		return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
	}
} // namespace pbd
