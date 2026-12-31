#include "Emu/PBD/core/session/pbd_freeze_external.h"

#include "Emu/PBD/core/session/pbd_freeze_probe.h"

namespace pbd::freeze_probe
{
	namespace
	{
		std::string wide_word(std::uint64_t value)
		{
			return word(static_cast<std::uint32_t>(value >> 32)) + word(static_cast<std::uint32_t>(value));
		}

		const char* fifo_state_name(std::uint32_t state)
		{
			// Values match FIFO::state; these describe the saved puller state, not a host driver stack.
			switch (state)
			{
			case 0: return "running";
			case 1: return "empty";
			case 2: return "spinning";
			case 3: return "nop";
			case 4: return "lock_wait";
			case 5: return "paused";
			default: return "unknown";
			}
		}
	} // namespace

	outside_ppu read_ppu_snapshot(const ppu_snapshot& snapshot)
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

	std::string outside_thread_text(std::uint32_t id, bool main, const outside_ppu& p,
		const char* kind, std::uint32_t object, std::uint32_t owner)
	{
		if (!p.available)
			return "ppu_id 0x" + word(id) + " main " + (main ? "1" : "0") +
			       " state_flags 0x" + word(p.state_flags) + " register_status unavailable wait_kind " + kind +
			       " object_id 0x" + word(object) + " owner_or_mutex_id 0x" + word(owner) + "\n";
		std::string text = "ppu_id 0x" + word(id) + " main " + (main ? "1" : "0") +
		                   " guest_pc 0x" + word(p.pc) + " guest_lr 0x" + wide_word(p.lr) +
		                   " state_flags 0x" + word(p.state_flags) + " current_function " + p.current_function +
		                   " last_function " + p.last_function;
		for (std::size_t i = 0; i < p.gpr.size(); ++i)
		{
			text += " r" + std::to_string(i + 3) + " 0x" + wide_word(p.gpr[i]);
			text += " call_r" + std::to_string(i + 3) + (p.in_function ? " 0x" + wide_word(p.call_args[i]) : " unavailable");
		}
		return text + " wait_kind " + kind + " object_id 0x" + word(object) + " owner_or_mutex_id 0x" + word(owner) +
		       " wait_source queue_or_join_census register_status owner_published\n";
	}

	std::string outside_graphics_text(const outside_graphics& g)
	{
		const auto field = [](bool present, std::uint32_t value)
		{
			return present ? "0x" + word(value) : std::string("unavailable");
		};
		return "freeze_state owner_published state_flags 0x" + word(g.state_flags) + " fifo_state " + std::to_string(g.fifo_state) + " fifo_state_name " +
		       fifo_state_name(g.fifo_state) + " command_offset " + field(g.fifo_present, g.command_offset) + " command_header " +
		       field(g.fifo_present, g.command_header) + " exec " + field(g.fifo_present, g.exec) + " get " + field(g.dma_present, g.get) + " put " +
		       field(g.dma_present, g.put) + " ref " + field(g.dma_present, g.ref) + " last_semaphore_cmd 0x" + word(g.semaphore_cmd) +
		       " last_semaphore_guest 0x" + word(g.semaphore_guest) + " flip_status " + std::to_string(g.flip_status) +
		       " active_wait unavailable fence unavailable driver_call unavailable\n";
	}
} // namespace pbd::freeze_probe
