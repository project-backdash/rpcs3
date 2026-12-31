#pragma once

#include <cstddef>

// What a test can ask of its own thread's allocations. failing_allocations.cpp replaces the operators for the whole test
// binary.
namespace pbd::test
{
	// Counted while `counting_allocations` is set, so a test can show that a path allocates nothing.
	extern constinit thread_local bool counting_allocations;
	extern constinit thread_local std::size_t counted_allocations;

	// While one lives, this thread's allocations of `at_least` bytes or more fail, as they would with memory short.
	// Over-aligned allocations use separate operators and are not intercepted.
	// Nested scopes restore the outer threshold. Make no check() in its scope: reporting one allocates.
	class failing_allocations
	{
		std::size_t previous;

	public:
		explicit failing_allocations(std::size_t at_least = 1) noexcept;
		~failing_allocations();
		failing_allocations(const failing_allocations&) = delete;
		failing_allocations& operator=(const failing_allocations&) = delete;
	};
} // namespace pbd::test
