#pragma once

#include "Emu/Cell/PPUThread.h"
#include "Emu/IdManager.h"
#include "Emu/Memory/vm_locking.h"

#include <memory>
#include <utility>

namespace cpu_counter
{
	void remove(cpu_thread*) noexcept;
}

namespace pbd::test
{
	// A PPU that never starts. Its constructor asks the id manager for the thread's id, and no manager made this one.
	inline std::unique_ptr<ppu_thread> make_ppu(const char* name, u32 id = ppu_thread::id_base)
	{
		struct restore_id
		{
			u32 previous;
			~restore_id()
			{
				id_manager::g_id = previous;
			}
		} saved{std::exchange(id_manager::g_id, id)};
		return std::make_unique<ppu_thread>(ppu_thread_params{}, name, 100);
	}

	// Makes such a PPU look like a guest thread that runs on this one: it holds its share of the memory lock and no
	// flag asks anything of it.
	struct running_ppu
	{
		ppu_thread& ppu;

		explicit running_ppu(ppu_thread& thread) : ppu(thread)
		{
			ppu.state.fetch_and(bs_t<cpu_flag>{});
			ppu.state += cpu_flag::wait + cpu_flag::memory;
			static_cast<void>(ppu.check_state());
		}
		~running_ppu()
		{
			vm::temporary_unlock(ppu);
			cpu_counter::remove(&ppu);
		}
		running_ppu(const running_ppu&) = delete;
		running_ppu& operator=(const running_ppu&) = delete;

		bool has_share() const
		{
			return vm::g_tls_locked && *vm::g_tls_locked == &ppu && !(ppu.state & (cpu_flag::wait + cpu_flag::memory));
		}
	};
} // namespace pbd::test
