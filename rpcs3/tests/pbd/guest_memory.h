#pragma once

#include "pbd_test.h"

#include "Emu/Memory/vm.h"
#include "Emu/System.h"

#include <initializer_list>

namespace pbd::test
{
	// Guest memory in the emulator's test mode, with the 64 KiB blocks at `blocks` zeroed and writable.
	struct guest_memory
	{
	private:
		guest_memory()
		{
			Emu.SetTestMode();
			vm::init();
		}

	public:
		explicit guest_memory(std::initializer_list<u32> blocks) : guest_memory()
		{
			for (const u32 base : blocks)
				add_block(base);
		}
		~guest_memory()
		{
			vm::close();
		}
		guest_memory(const guest_memory&) = delete;
		guest_memory& operator=(const guest_memory&) = delete;

		void add_block(u32 base)
		{
			check(vm::map(base, 0x10000, vm::block_size_64k));
			check(vm::falloc(base, 0x10000));
		}
	};
} // namespace pbd::test
