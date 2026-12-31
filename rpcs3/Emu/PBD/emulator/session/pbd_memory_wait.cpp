#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/CPU/CPUThread.h"
#include "Emu/Memory/vm_locking.h"

#include <thread>

// A thread without its share carries cpu_flag::wait, which is what an exclusive store waits for.
pbd::memory_wait::memory_wait(cpu_thread& thread) noexcept
	: m_thread(thread), m_released(!(thread.state & cpu_flag::wait))
{
	if (m_released)
		vm::temporary_unlock(m_thread);
}

pbd::memory_wait::~memory_wait()
{
	++s_generation;
	if (m_released)
		take_memory_share(m_thread);
}

void pbd::take_memory_share(cpu_thread& thread)
{
	// As vm::range_lock_internal does: with `temp` the check takes the share back, waits for a store in progress and for
	// cpu_thread::suspend_all, and leaves everything else to the thread's next check.
	thread.state += cpu_flag::wait + cpu_flag::temp;
	static_cast<void>(thread.check_state());
	// The check gives a thread that is about to stop no share, but the caller may still read or write guest memory on its
	// way out.
	if (vm::g_tls_locked && *vm::g_tls_locked == &thread)
		return;
	do
	{
		thread.state += cpu_flag::wait + cpu_flag::memory;
		vm::passive_lock(thread);
		thread.state -= cpu_flag::wait + cpu_flag::memory;
		// A store that began before `wait` was gone did not wait for this thread.
	} while (vm::g_range_lock_bits[1]);
}

void pbd::sleep_unlocked(cpu_thread& thread, std::chrono::milliseconds time)
{
	const memory_wait away{thread};
	std::this_thread::sleep_for(time);
}

void pbd::yield_unlocked(cpu_thread& thread)
{
	const memory_wait away{thread};
	std::this_thread::yield();
}
