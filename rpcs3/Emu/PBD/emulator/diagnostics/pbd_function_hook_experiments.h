#pragma once

// Experiments of the function hooks: more ways to leave work out of a re-executed frame. Only a diagnostic build has them. The hooks call the steps below
// without build checks; a diagnostic build defines them in pbd_function_hook_experiments.cpp, a player build gives each its empty answer here.

#include "Emu/PBD/emulator/game/pbd_function_hook_state.h"
#ifdef PBD_DIAGNOSTIC_BUILD
#include "Emu/PBD/core/rollback/pbd_skip_guard.h"
#endif

namespace pbd::json
{
	class object_writer;
}

namespace pbd::fn_hook::detail
{
	struct hook_event;

#ifdef PBD_DIAGNOSTIC_BUILD
	struct skip_experiments
	{
		// PBD_FN_SKIP_GATE=effects_draw permits skipping the effects draw only when its kill path cannot run: verdict 1 =
		// kill table value 2, 2 = unknown object type, 3 = invalid index or unreadable data; 0 permits the skip.
		bool gate_effects_draw = false;
		u64 gate_effects_skipped = 0, gate_effects_vetoed = 0;
		std::array<u64, 4> gate_effects_veto_reason{};

		// PBD_FN_DISPATCH: guest instructions that call a task, each with its function-slot offset (exec 0x08, draw/cull
		// 0x0c/0x10), in the order given. Only the first match supplies the slot, even if the task is unknown.
		// PBD_FN_SKIP_TASKS (sorted) may be skipped there.
		std::vector<std::pair<u32, u32>> dispatch_sites;
		std::vector<u32> skippable_tasks;
		u64 ignored_skips = 0; // of a task whose call has no compiled way around it
		// The task the probe at hand dispatches (0: none).
		u32 task = 0;

		// PBD_SKIP_GUARD: skips a draw routine only when the live frame's record of it allows that.
		bool guard = false, guard_record = false;
		skip_guard_history guard_history;

		// PBD_FN_REGS: up to two registers kept with each probe row (32: lr, -1: none).
		std::array<int, 2> registers{-1, -1};
	};
#endif

	struct hook_experiments
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		static skip_experiments& skipping() noexcept;

		// config's steps: the probes the skip guard needs, the requested skips and gates, everything else.
		static void add_probes(config& c);
		static void add_skips(config& c);
		static void configure();
		// The probes the switched-on experiments cannot do without, each with the name of its experiment.
		static std::vector<std::pair<const char*, u32>> required_probes();

		static void begin_boundary(u32 tick, bool replay) noexcept;

		// hook_event::run()'s steps, in its order. The first may only take a skip back, the second may set one.
		static void gates(hook_event& event);
		static void skips(hook_event& event);
		// Two values for the probe's row.
		static std::array<u64, 2> row_values(const ppu_thread& ppu) noexcept;

		static void write_summary(const config& c, pbd::json::object_writer& summary);
		// The files of their own the experiments leave, by name.
		static std::vector<std::pair<const char*, std::string>> reports(const config& c);
#else
		static void add_probes(config&) noexcept {}
		static void add_skips(config&) noexcept {}
		static void configure() noexcept {}
		static std::vector<std::pair<const char*, u32>> required_probes() noexcept
		{
			return {};
		}
		static void begin_boundary(u32, bool) noexcept {}
		static void gates(hook_event&) noexcept {}
		static void skips(hook_event&) noexcept {}
		static std::array<u64, 2> row_values(const ppu_thread&) noexcept
		{
			return {};
		}
		static void write_summary(const config&, pbd::json::object_writer&) noexcept {}
		static std::vector<std::pair<const char*, std::string>> reports(const config&) noexcept
		{
			return {};
		}
#endif
	};
} // namespace pbd::fn_hook::detail
