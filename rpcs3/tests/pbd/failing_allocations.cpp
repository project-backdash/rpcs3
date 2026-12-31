#include "failing_allocations.h"

#include <cstdlib>
#include <new>

constinit thread_local bool pbd::test::counting_allocations = false;
constinit thread_local std::size_t pbd::test::counted_allocations = 0;

// The size from which this thread's allocations fail; 0 while none do.
static thread_local std::size_t failing_from = 0;

pbd::test::failing_allocations::failing_allocations(std::size_t at_least) noexcept
	: previous(failing_from)
{
	failing_from = at_least;
}

pbd::test::failing_allocations::~failing_allocations()
{
	failing_from = previous;
}

// Allocation still goes to malloc and free, as the default operators do, so the rest of the binary runs as before.
void* operator new(std::size_t size)
{
	if (pbd::test::counting_allocations)
		++pbd::test::counted_allocations;
	if (failing_from && size >= failing_from)
		throw std::bad_alloc();
	if (void* block = std::malloc(size ? size : 1))
		return block;
	throw std::bad_alloc();
}

// The address checker has its own, whose blocks the operator delete below may not free.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
	if (pbd::test::counting_allocations)
		++pbd::test::counted_allocations;
	if (failing_from && size >= failing_from)
		return nullptr;
	return std::malloc(size ? size : 1);
}

// The default array forms call the ones above, but the address checker's do not.
void* operator new[](std::size_t size)
{
	return operator new(size);
}

void* operator new[](std::size_t size, const std::nothrow_t& tag) noexcept
{
	return operator new(size, tag);
}

void operator delete(void* block) noexcept
{
	std::free(block);
}

void operator delete(void* block, std::size_t) noexcept
{
	std::free(block);
}

void operator delete[](void* block) noexcept
{
	std::free(block);
}

void operator delete[](void* block, std::size_t) noexcept
{
	std::free(block);
}
