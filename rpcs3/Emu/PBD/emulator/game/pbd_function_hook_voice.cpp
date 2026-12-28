#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "pbd_function_hook_state.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/rollback/pbd_session_hooks.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_timer.h"
#include "Emu/System.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <algorithm>
#include <filesystem>

namespace pbd::fn_hook
{
	using namespace detail;

	namespace detail
	{
		voice_state& voice_runtime() noexcept
		{
			static voice_state instance;
			return instance;
		}

		constexpr u32 voice_restore_bit = 0x80000000u;
		thread_local u32 voice_depth = 0;
		thread_local bool voice_owned = false;
		thread_local u32 voice_slot = 0;
		thread_local u32 allocation_depth = 0;
		thread_local bool allocation_succeeded = false;

		// False when the thread has to stop: the wait then ends without a result, which is no fault of the voices.
		bool voice_yield(ppu_thread& ppu) noexcept
		{
			sys_timer_usleep(ppu, 100);
			return !ppu.check_state();
		}

		void voice_fault_stop(voice_state& c, const char* reason, u32 thread, u32 owner) noexcept
		{
			c.faults.fetch_add(1);
			pbd_fn_log.fatal("voice fault (%s): thread 0x%x owner 0x%x tick %u; scheduling no-save termination",
				reason, thread, owner, current_tick.load());
			try
			{
				const u64 emulation = static_cast<u64>(Emu.GetEmulationIdentifier());
				Emu.CallFromMainThread([emulation]
					{
						if (static_cast<u64>(Emu.GetEmulationIdentifier()) == emulation)
							Emu.Kill(true, false);
					},
					nullptr, false);
				c.fail_stops.fetch_add(1);
			}
			catch (...)
			{
				pbd_fn_log.fatal("could not schedule the no-save voice fault stop");
			}
		}

		// Caller holds lease_mutex, where the audio threads and the main thread meet: this counts and keeps the newest event,
		// and nothing more. A sequence is host history and is never rewound with a game tick.
		void note_foreign_claim(voice_state& c, ppu_thread& ppu, bool leave, u32 slot) noexcept
		{
			c.foreign_sequence++;
			c.foreign_last = {ppu.id, current_tick.load(), current_pass.load(), slot, leave};
		}

		void voice_enter(ppu_thread& ppu) noexcept
		{
			auto& c = voice_runtime();
			if (voice_depth++)
			{
				if (ppu.id != pbd::supported_game::main_ppu_id)
				{
					std::lock_guard lock(c.lease_mutex);
					note_foreign_claim(c, ppu, false, 0);
				}
				return; // Nested claims share the outer lease, but each event is still counted.
			}
			voice_slot = 0;
			u32 state = c.activity.load();
			for (;;)
			{
				{
					std::lock_guard lock(c.lease_mutex);
					if (!(state & voice_restore_bit) && c.activity.compare_exchange_weak(state, state + 1))
					{
						if (ppu.id != pbd::supported_game::main_ppu_id)
						{
							c.foreign_active++;
							note_foreign_claim(c, ppu, false, 0);
						}
						break;
					}
				}
				// A restore contains only bounded memory writes; it must finish before another claim can enter.
				voice_yield(ppu);
				state = c.activity.load();
			}
			c.claims.fetch_add(1);
			const auto until = hook_clock::now() + std::chrono::microseconds(c.timeout_us);
			bool contended = false;
			for (;;)
			{
				u32 free = 0;
				if (c.owner.compare_exchange_strong(free, ppu.id))
				{
					voice_owned = true;
					break;
				}
				if (!contended)
				{
					c.contentions.fetch_add(1);
					contended = true;
				}
				if (hook_clock::now() >= until)
				{
					c.timeouts.fetch_add(1);
					voice_fault_stop(c, "claim_timeout", ppu.id, c.owner.load());
					break; // lease stays counted until safe termination; no restore may overlap it
				}
				if (!voice_yield(ppu))
					break;
			}
		}

		void voice_leave(ppu_thread& ppu) noexcept
		{
			auto& c = voice_runtime();
			if (!voice_depth)
			{
				c.balance_errors.fetch_add(1);
				return;
			}
			if (--voice_depth)
			{
				if (ppu.id != pbd::supported_game::main_ppu_id)
				{
					std::lock_guard lock(c.lease_mutex);
					note_foreign_claim(c, ppu, true, voice_slot);
				}
				return;
			}
			if (voice_owned)
			{
				c.owner.store(0);
				voice_owned = false;
			}
			std::lock_guard lock(c.lease_mutex);
			if (ppu.id != pbd::supported_game::main_ppu_id)
			{
				note_foreign_claim(c, ppu, true, voice_slot);
				if (c.foreign_active)
					c.foreign_active--;
				else
					c.balance_errors.fetch_add(1);
			}
			c.activity.fetch_sub(1);
		}
		void voice_actions(ppu_thread& ppu, u32 address)
		{
			auto& c = voice_runtime();
			trace_voice(ppu, address);
			const bool claim_return = address == game_code::voice_claim_returns[0] || address == game_code::voice_claim_returns[1];
			if (address == game_code::voice_claim)
			{
				if (!allocation_depth++)
					allocation_succeeded = false;
			}
			else if (address == game_code::voice_chosen && allocation_depth)
				allocation_succeeded = true;
			else if (claim_return && allocation_depth && !--allocation_depth)
			{
				const u64 now = pbd::steady_us();
				std::unique_lock lock(c.lease_mutex);
				const auto exhausted = c.health.exhausted;
				c.health.observe(allocation_succeeded, now);
				const bool newly_exhausted = c.health.exhausted != exhausted;
				const auto streak = c.health.streak;
				lock.unlock();
				if (newly_exhausted)
					pbd_fn_log.error("Sound voice pool exhausted: %u consecutive failed allocations, tick %u", streak, current_tick.load());
			}

			if (c.lock)
			{
				if (address == game_code::voice_claim)
					voice_enter(ppu);
				else if (claim_return)
					voice_leave(ppu);
				else if (address == game_code::voice_chosen)
					voice_slot = static_cast<u32>(ppu.gpr[3]);
			}
			// All claimers participate, including the music feeder (before the owner-only filter).
			delay_free_check(ppu, address);
		}

#ifdef PBD_DIAGNOSTIC_BUILD
		// Widens the game's free-check/claim window.
		void delay_free_check(ppu_thread& ppu, u32 address) noexcept
		{
			auto& t = cfg().test;
			if (address != game_code::voice_chosen || !t.voice_delay_us)
				return;
			const u32 voice = static_cast<u32>(ppu.gpr[3]);
			const auto n = t.voice_delays.fetch_add(1) + 1;
			// A guest-aware sleep releases the PPU scheduler slot; a host mutex/sleep alone can starve the other claimer.
			sys_timer_usleep(ppu, t.voice_delay_us);
			if (!ppu.check_state() && vm::check_addr(voice + 0x40, vm::page_readable, 1) && vm::read8(voice + 0x40))
			{
				t.voice_stale.fetch_add(1);
				pbd_fn_log.error(
					"stale voice claim: thread 0x%x voice 0x%x tick %u after free-check delay %u us", ppu.id, voice, current_tick.load(), t.voice_delay_us);
			}
			if (n <= 4)
				pbd_fn_log.warning("voice delay: thread 0x%x voice 0x%x tick %u (%u us)", ppu.id, voice, current_tick.load(), t.voice_delay_us);
		}
#endif

	} // namespace detail

	u64 voice_checkpoint_token() noexcept
	{
		auto& c = voice_runtime();
		if (!c.lock)
			return 0;
		std::lock_guard lock(c.lease_mutex);
		// A capture that overlaps a foreign lease is conservatively unsafe even if its enter preceded the capture.
		return c.foreign_sequence | (c.foreign_active ? (u64{1} << 63) : 0);
	}

	bool voice_restore_history_ok(u64 token, u32 target, u32 from) noexcept
	{
		auto& c = voice_runtime();
		if (!c.lock)
			return true;
		std::lock_guard lock(c.lease_mutex);
		if (token == c.foreign_sequence)
			return true;
		c.foreign_claim_rewound.fetch_add(1);
		const auto& last = c.foreign_last;
		pbd_fn_log.error(
			"voice_foreign_claim_rewound: refusing restore %u -> %u, snapshot token 0x%x current sequence %u; last %s: thread 0x%x tick %u replay %u slot 0x%x",
			from, target, token, c.foreign_sequence, last.leave ? "leave" : "enter", last.thread, last.tick, last.replay, last.slot);
		return false; // A detector is not permission to overwrite/exclude foreign-owned slots.
	}

	bool voice_boundary_ok() noexcept
	{
		auto& c = voice_runtime();
		if (!c.lock)
			return true;
		std::lock_guard lock(c.lease_mutex);
		const u32 active = c.activity.load() & ~voice_restore_bit;
		const bool ok = active >= c.foreign_active && active - c.foreign_active == (voice_depth ? 1u : 0u) && voice_depth == 0;
		if (!ok && c.balance_errors.fetch_add(1) == 0)
			pbd_fn_log.error(
				"voice lease imbalance: activity %u foreign %u owner depth %u tick %u", active, c.foreign_active, voice_depth, current_tick.load());
		return ok;
	}

	struct voice_trace_file
	{
		pbd::diagnostic_output output;
		std::mutex mutex;
		std::atomic<u64> sequence{0};
		std::atomic<bool> enabled{false};
		voice_trace_file()
		{
			static_cast<void>(open_environment_path());
		}
		bool open_environment_path() noexcept
		{
			try
			{
				const auto* path = pbd::configuration::current().find_native("PBD_VOICE_TRACE");
				if (!path || !*path)
					return true;
				if (!std::filesystem::path(path).is_absolute())
					return false;
				const auto utf8 = pbd::env::to_utf8(path);
				const bool opened = output.open(utf8, fs::write_new + fs::isfile);
				enabled.store(opened, std::memory_order_relaxed);
				return opened;
			}
			catch (...)
			{
				pbd_fn_log.warning("Voice trace unavailable: %s", pbd::current_exception_text());
				enabled.store(false, std::memory_order_relaxed);
				return false;
			}
		}
		u64 next() noexcept
		{
			return ++sequence;
		}
		void write(const std::string& text) noexcept
		{
			std::lock_guard lock(mutex);
			if (enabled.load(std::memory_order_relaxed) && output.write(text.data(), text.size()) != text.size())
				enabled.store(false, std::memory_order_relaxed);
		}
	};
	voice_trace_file& voice_trace() noexcept
	{
		static voice_trace_file value;
		return value;
	}

	bool voice_restore_begin(ppu_thread& ppu) noexcept
	{
		auto& c = voice_runtime();
		if (!c.lock)
			return true;
		const auto until = hook_clock::now() + std::chrono::microseconds(c.timeout_us);
		bool waited = false;
		for (;;)
		{
			u32 idle = 0;
			if (c.activity.compare_exchange_strong(idle, voice_restore_bit))
			{
				c.restores.fetch_add(1);
				return true;
			}
			if (!waited)
			{
				c.restore_waits.fetch_add(1);
				waited = true;
			}
			if (hook_clock::now() >= until)
			{
				c.restore_refused.fetch_add(1);
				voice_fault_stop(c, "restore_timeout", ppu.id, c.owner.load());
				return false;
			}
			if (!voice_yield(ppu))
				return false;
		}
	}

	void voice_restore_end() noexcept
	{
		auto& c = voice_runtime();
		if (c.lock)
			c.activity.fetch_and(~voice_restore_bit);
	}
	void detail::trace_voice(ppu_thread& ppu, u32 address)
	{
		// Trace only (PBD_VOICE_TRACE=<absolute path>): every voice-claim probe event by every thread,
		// with the session tick and whether the main thread is re-executing, so a missing or repeated voice can be located.
		const auto& probes = game_code::voice_probes;
		if (std::find(probes.begin(), probes.end(), address) != probes.end() && voice_trace().enabled.load(std::memory_order_relaxed))
		{
			const bool replaying = g_pbd_replay_frame.load(std::memory_order_relaxed);
			const u64 sequence = voice_trace().next();
			const u32 tick = current_tick.load();
			const auto hex = [](u32 value)
			{
				return fmt::format("0x%x", value);
			};
			voice_trace().write(pbd::json::object_writer{}
					.integer("seq", sequence)
					.string("pc", hex(address))
					.string("thread", hex(ppu.id))
					.boolean("main", ppu.id == pbd::supported_game::main_ppu_id)
					.integer("tick", tick)
					.boolean("replay", replaying)
					.string("r3", hex(static_cast<u32>(ppu.gpr[3])))
					.string("r4", hex(static_cast<u32>(ppu.gpr[4])))
					.string("r5", hex(static_cast<u32>(ppu.gpr[5])))
					.string("lr", hex(static_cast<u32>(ppu.lr)))
					.line());
		}
	}

} // namespace pbd::fn_hook
