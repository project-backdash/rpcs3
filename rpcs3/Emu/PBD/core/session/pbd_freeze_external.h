#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace pbd::freeze_probe
{
	struct ppu_snapshot
	{
		std::uint32_t state_flags = 0, pc = 0;
		std::uint64_t lr = 0;
		std::array<std::uint64_t, 4> gpr{}, call_args{};
		const char* current_function = nullptr;
		const char* last_function = nullptr;
	};

	struct outside_ppu
	{
		std::uint32_t state_flags = 0, pc = 0;
		std::uint64_t lr = 0;
		std::array<std::uint64_t, 4> gpr{}, call_args{};
		std::string current_function = "none", last_function = "none";
		bool in_function = false, available = false;
	};

	// The producer owns both function names and must keep them readable until this call finishes copying them.
	outside_ppu read_ppu_snapshot(const ppu_snapshot& snapshot);

	std::string outside_thread_text(std::uint32_t id, bool main, const outside_ppu& p,
		const char* kind, std::uint32_t object, std::uint32_t owner);

	struct outside_graphics
	{
		bool fifo_present = false, dma_present = false;
		std::uint32_t state_flags = 0, fifo_state = 0, command_offset = 0, command_header = 0;
		std::uint32_t exec = 0, get = 0, put = 0, ref = 0;
		std::uint32_t semaphore_cmd = 0, semaphore_guest = 0, flip_status = 0;
	};

	std::string outside_graphics_text(const outside_graphics& g);
} // namespace pbd::freeze_probe
