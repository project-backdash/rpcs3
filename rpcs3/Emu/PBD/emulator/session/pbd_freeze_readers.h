#pragma once

#include "Emu/PBD/core/session/pbd_freeze_external.h"
#include <memory>

namespace pbd::freeze_probe
{
	// Called exclusively by the PPU owner through deferred diagnostic work.
	template <typename Ppu>
	ppu_snapshot capture_ppu(const Ppu& ppu) noexcept
	{
		ppu_snapshot out;
		out.state_flags = static_cast<std::uint32_t>(ppu.state.load());
		out.pc = ppu.cia;
		out.lr = ppu.lr;
		out.current_function = ppu.current_function;
		out.last_function = ppu.last_function;
		for (std::size_t i = 0; i < out.gpr.size(); ++i)
		{
			out.gpr[i] = ppu.gpr[i + 3];
			if (out.current_function)
				out.call_args[i] = ppu.syscall_args[i];
		}
		return out;
	}

	inline outside_ppu read_ppu_snapshot(const ppu_snapshot& snapshot)
	{
		outside_ppu out;
		out.available = true;
		out.state_flags = snapshot.state_flags;
		out.pc = snapshot.pc;
		out.lr = snapshot.lr;
		out.gpr = snapshot.gpr;
		out.call_args = snapshot.call_args;
		out.in_function = snapshot.current_function != nullptr;
		if (snapshot.current_function)
			out.current_function = snapshot.current_function;
		if (snapshot.last_function)
			out.last_function = snapshot.last_function;
		return out;
	}

	// Called exclusively by the RSX owner. Read the same saved FIFO and semaphore history as RSX dump_regs. GET in the DMA control
	// can lag EXEC in the FIFO puller, so retain both instead of presenting either as a live host PC.
	template <typename Rsx, typename Display>
	outside_graphics capture_graphics(const Rsx& rsx, const Display& display)
	{
		outside_graphics out;
		out.state_flags = static_cast<std::uint32_t>(rsx.state.load());
		out.fifo_state = static_cast<std::uint32_t>(rsx.performance_counters.state);
		if (const auto* fifo = std::to_address(rsx.fifo_ctrl))
		{
			out.fifo_present = true;
			out.command_offset = fifo->pbd_cmd_pos();
			out.command_header = fifo->last_cmd();
			out.exec = fifo->get_pos();
		}
		if (const auto* ctrl = rsx.ctrl)
		{
			out.dma_present = true;
			out.get = ctrl->get.load();
			out.put = ctrl->put.load();
			out.ref = ctrl->ref.load();
		}
		out.semaphore_cmd = rsx.last_sema_cmd;
		out.semaphore_guest = rsx.last_sema_addr;
		out.flip_status = display.get_flip_status();
		return out;
	}

}
