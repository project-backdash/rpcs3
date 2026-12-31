#pragma once

#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/Memory/vm_locking.h"

namespace pbd::indicator_memory
{
	// Called only inside the running main PPU, with the VM share it already holds. Never acquire a range
	// lock or retry a missed sample. The move helpers check table bounds before following a pointer.
	inline bool owns_memory(ppu_thread& ppu) noexcept
	{
		return vm::g_tls_locked && *vm::g_tls_locked == &ppu && !(ppu.state & cpu_flag::wait);
	}
	struct reader
	{
		bool valid = true;
		template <typename T>
		u32 get(u32 at) noexcept
		{
			if (!valid || at % sizeof(T) || !vm::check_addr(at, vm::page_readable, sizeof(T)))
			{
				valid = false;
				return ~0u;
			}
			return +*vm::get_super_ptr<T>(at);
		}
		u32 word(u32 at) noexcept
		{
			return get<u32>(at);
		}
		u32 half(u32 at) noexcept
		{
			return get<u16>(at);
		}
		u32 byte(u32 at) noexcept
		{
			return get<u8>(at);
		}
	};
} // namespace pbd::indicator_memory
