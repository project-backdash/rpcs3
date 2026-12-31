#pragma once

#include <chrono>
#include <cstdint>

class cpu_thread;

namespace pbd
{
	// A wait of the host inside a guest thread's callback. A running guest thread holds a share of the lock on guest memory
	// (vm::passive_lock), and an exclusive store of another thread waits until every holder has let go of its share. A wait
	// that kept the share could so hold up the very thread it waits for.
	//
	// The share is away while this object lives, and it is back before the next line after it runs, whether the wait ended
	// by itself, for a stop or by an exception. Other threads may have written guest memory meanwhile: what was read before
	// the wait has to be read again. A share that the caller had already let go stays away.
	//
	// The guest's own scheduler takes no part: a suspension or a signal that arrived meanwhile is left for the check that the
	// guest thread makes when it goes on. Only a pause of the whole emulation holds the thread here.
	class memory_wait
	{
	public:
		explicit memory_wait(cpu_thread& thread) noexcept;
		~memory_wait();
		memory_wait(const memory_wait&) = delete;
		memory_wait& operator=(const memory_wait&) = delete;

		// Observations on this thread must be taken afresh after any wait, even inside one callback.
		static std::uint64_t generation() noexcept
		{
			return s_generation;
		}

	private:
		inline static thread_local std::uint64_t s_generation = 0;
		cpu_thread& m_thread;
		const bool m_released;
	};

	// Brings back a share that vm::temporary_unlock took away, for a wait that no memory_wait can hold: a paused thread gets
	// its share only when the emulation goes on.
	void take_memory_share(cpu_thread& thread);

	// One pass of a loop that looks at something again and again.
	void sleep_unlocked(cpu_thread& thread, std::chrono::milliseconds time);
	void yield_unlocked(cpu_thread& thread);
} // namespace pbd
