#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "pbd_guest_call.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/System.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string>
#include <tuple>
#include <utility>

extern thread_local std::string (*g_tls_log_prefix)();

LOG_CHANNEL(pbd_call_log, "PBD game call");

namespace pbd::guest_call
{
	namespace
	{
		// The stack given to a routine and everything it calls, and the bytes at its low end that show whether that was enough.
		// The title's main stack has 128 KB, and a frame of a fight uses about 10 KB of it.
		constexpr u32 stack_bytes = 0x8000, guard_bytes = 0x100;
		// The caller's frame above the routine's own: the linkage area, then the argument block.
		constexpr u32 frame_bytes = 0x100;

		thread_local bool calling = false;

		struct calling_scope
		{
			bool previous = std::exchange(calling, true);
			~calling_scope()
			{
				calling = previous;
			}
		};

		u64 stack_top(const ppu_thread& ppu) noexcept
		{
			return ppu.gpr[1] & ~u64{15};
		}

		bool stack_available(const ppu_thread& ppu)
		{
			const u64 top = stack_top(ppu), end = u64{ppu.stack_addr} + ppu.stack_size;
			return ppu.gpr[1] <= 0xffffffffu && top >= u64{ppu.stack_addr} + stack_bytes && top <= end &&
			       vm::check_addr(static_cast<u32>(top - stack_bytes), vm::page_writable, stack_bytes);
		}

		// Every single value of the thread that a routine may change, named once for saving, putting back and comparing.
		template <typename Thread>
		auto single_values(Thread& ppu) noexcept
		{
			return std::tie(ppu.xer.so, ppu.xer.ov, ppu.xer.ca, ppu.xer.cnt, ppu.lr, ppu.ctr, ppu.cia, ppu.vrsave, ppu.nj, ppu.jm_mask,
				ppu.raddr, ppu.rtime, ppu.use_full_rdata, ppu.res_cached, ppu.res_notify, ppu.res_notify_time, ppu.res_notify_postpone_streak,
				ppu.block_hash, ppu.exec_bytes, ppu.start_time, ppu.end_time, ppu.cancel_sleep,
				ppu.last_ftsc, ppu.last_ftime, ppu.last_faddr, ppu.last_fail, ppu.last_succ,
				ppu.current_function, ppu.last_function, ppu.current_module, g_tls_log_prefix,
				ppu.loaded_from_savestate, ppu.optional_savestate_state, ppu.interrupt_thread_executing, ppu.stop_flag_removal_protection,
				ppu.call_history.index, ppu.call_history.last_r1, ppu.call_history.last_r2,
				ppu.syscall_history.index, ppu.syscall_history.count_debug_arguments);
		}
		auto copy_single_values(const ppu_thread& ppu)
		{
			return std::apply([](const auto&... value)
				{
					return std::tuple(value...);
				},
				single_values(ppu));
		}

		struct guest_context
		{
			std::array<u64, 32> gpr{};
			std::array<f64, 32> fpr{};
			std::array<v128, 32> vr{};
			std::array<u8, 32> cr{}, fpscr{};
			std::array<std::byte, 128> rdata{};
			std::array<u64, 8> syscall_args{};
			v128 sat;
			decltype(copy_single_values(std::declval<const ppu_thread&>())) single;
			decltype(ppu_thread::hv_ctx) hv_ctx;
			decltype(ppu_thread::call_history_t::data) calls;
			decltype(ppu_thread::syscall_history_t::data) syscalls;
			decltype(ppu_thread::hle_func_calls_with_toc_info) hle_func_calls;

			explicit guest_context(const ppu_thread& ppu)
				: sat(ppu.sat), single(copy_single_values(ppu)), hv_ctx(ppu.hv_ctx), calls(ppu.call_history.data), syscalls(ppu.syscall_history.data),
				  hle_func_calls(ppu.hle_func_calls_with_toc_info)
			{
				std::memcpy(gpr.data(), ppu.gpr, sizeof(ppu.gpr));
				std::memcpy(fpr.data(), ppu.fpr, sizeof(ppu.fpr));
				std::memcpy(vr.data(), ppu.vr, sizeof(ppu.vr));
				std::memcpy(cr.data(), ppu.cr.bits, sizeof(ppu.cr.bits));
				std::memcpy(fpscr.data(), ppu.fpscr.bits.bits, sizeof(ppu.fpscr.bits.bits));
				std::memcpy(rdata.data(), ppu.rdata, sizeof(ppu.rdata));
				std::memcpy(syscall_args.data(), ppu.syscall_args, sizeof(ppu.syscall_args));
			}
			void restore(ppu_thread& ppu) noexcept
			{
				std::memcpy(ppu.gpr, gpr.data(), sizeof(ppu.gpr));
				std::memcpy(ppu.fpr, fpr.data(), sizeof(ppu.fpr));
				std::memcpy(ppu.vr, vr.data(), sizeof(ppu.vr));
				std::memcpy(ppu.cr.bits, cr.data(), sizeof(ppu.cr.bits));
				std::memcpy(ppu.fpscr.bits.bits, fpscr.data(), sizeof(ppu.fpscr.bits.bits));
				std::memcpy(ppu.rdata, rdata.data(), sizeof(ppu.rdata));
				std::memcpy(ppu.syscall_args, syscall_args.data(), sizeof(ppu.syscall_args));
				ppu.sat = sat;
				single_values(ppu) = single;
				ppu.hv_ctx = hv_ctx;
				ppu.call_history.data.swap(calls);
				ppu.syscall_history.data.swap(syscalls);
				ppu.hle_func_calls_with_toc_info.swap(hle_func_calls);
			}
			bool registers_match(const ppu_thread& ppu) const noexcept
			{
				return !std::memcmp(gpr.data(), ppu.gpr, sizeof(ppu.gpr)) && !std::memcmp(fpr.data(), ppu.fpr, sizeof(ppu.fpr)) &&
				       !std::memcmp(vr.data(), ppu.vr, sizeof(ppu.vr)) && !std::memcmp(cr.data(), ppu.cr.bits, sizeof(ppu.cr.bits)) &&
				       !std::memcmp(fpscr.data(), ppu.fpscr.bits.bits, sizeof(ppu.fpscr.bits.bits)) &&
				       !std::memcmp(rdata.data(), ppu.rdata, sizeof(ppu.rdata)) &&
				       !std::memcmp(syscall_args.data(), ppu.syscall_args, sizeof(ppu.syscall_args)) &&
				       !std::memcmp(&sat, &ppu.sat, sizeof(sat)) && !std::memcmp(&hv_ctx, &ppu.hv_ctx, sizeof(hv_ctx)) && single_values(ppu) == single;
			}
		};

		// The registers and the stack below the caller, put back at the latest when the scope ends.
		struct saved_thread
		{
			ppu_thread& ppu;
			guest_context context;
			u32 stack_address;
			std::array<u8, stack_bytes> stack{};
			bool armed = false, restored = false;

			explicit saved_thread(ppu_thread& value)
				: ppu(value), context(value), stack_address(static_cast<u32>(stack_top(value) - stack_bytes))
			{
				armed = pbd::guest_memory::access(stack_address, stack.data(), stack_bytes, false);
			}
			~saved_thread()
			{
				if (!restored)
					restore();
			}
			bool guard_unchanged() const
			{
				std::array<u8, guard_bytes> guard{};
				return pbd::guest_memory::access(stack_address, guard.data(), guard_bytes, false) && !std::memcmp(guard.data(), stack.data(), guard_bytes);
			}
			// Whether everything holds its saved value again.
			bool restore() noexcept
			{
				restored = true;
				std::array<u8, stack_bytes> readback{};
				const bool stack_restored = armed && pbd::guest_memory::access(stack_address, stack.data(), stack_bytes, true) &&
				                            pbd::guest_memory::access(stack_address, readback.data(), stack_bytes, false) && readback == stack;
				context.restore(ppu);
				return stack_restored && context.registers_match(ppu);
			}
		};

		// What no routine leaves changed: the thread's priority and debugger mode, and the emulation it runs in.
		struct control_state
		{
			u64 priority;
			ppu_debugger_mode debugger;
			u64 generation;

			explicit control_state(const ppu_thread& ppu)
				: priority(ppu.prio.load().all), debugger(ppu.debugger_mode.load()), generation(static_cast<u64>(Emu.GetEmulationIdentifier()))
			{
			}
			bool operator==(const control_state&) const = default;
		};
	} // namespace

	result call(ppu_thread& ppu, u32 entry, const arguments& given, const std::function<bool()>& prepare)
	{
		if (!stack_available(ppu))
			return {"guest_call_stack_unavailable"};
		saved_thread saved(ppu);
		if (!saved.armed)
			return {"guest_call_stack_unreadable"};
		const control_state before(ppu);
		const calling_scope scope;
		result out;
		try
		{
			if (prepare && !prepare())
				out.refusal = "guest_call_not_prepared";
			else
			{
				ppu.gpr[1] = stack_top(ppu) - frame_bytes;
				ppu.gpr[3] = given.r3;
				ppu.gpr[4] = given.r4;
				if (given.f1)
					ppu.fpr[1] = *given.f1;
				// A thread loaded from a savestate treats its first call's return address specially; that rule must not turn
				// this call into its outer continuation.
				ppu.loaded_from_savestate = false;
				ppu.fast_call(entry, pbd::supported_game::toc);
				out.r3 = static_cast<u32>(ppu.gpr[3]);
				out.f1 = ppu.fpr[1];
				// The routine is left early only on a stopped state. Every other flag is asynchronous work the thread does at its
				// next check, so it does not fail the call.
				if (::is_stopped(ppu.state.load()))
					out.refusal = "guest_call_stopped";
				else if (control_state(ppu) != before)
					out.refusal = "guest_call_control_state_changed";
			}
		}
		catch (...)
		{
			out.refusal = "guest_call_threw";
		}
		const bool within_stack = saved.guard_unchanged();
		out.thread_restored = saved.restore();
		if (!out.thread_restored)
			out.refusal = "guest_call_thread_not_restored";
		else if (!within_stack)
			out.refusal = "guest_call_stack_exceeded";
		if (out.refusal)
			pbd_call_log.warning("The game's routine at 0x%x did not do its work: %s", entry, out.refusal);
		return out;
	}

	u32 argument_block(const ppu_thread& ppu) noexcept
	{
		return static_cast<u32>(stack_top(ppu) - block_bytes);
	}

	bool active() noexcept
	{
		return calling;
	}
} // namespace pbd::guest_call
