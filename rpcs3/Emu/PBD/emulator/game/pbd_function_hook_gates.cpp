#include "stdafx.h"
#include "pbd_function_hook_event.h"
#include "Emu/PBD/emulator/display/pbd_present_pacing.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_session_policy.h"

namespace pbd::fn_hook::detail
{
	namespace random_core = pbd::supported_game::random_core;
	namespace random_tls = pbd::supported_game::random_tls;

	// A screen slot's node: the serial its weak handle must match, and its state word, which reads gate_state_ready once
	// the slot is ready.
	static constexpr u32 gate_node_serial = 0xc, gate_node_state = 0x48, gate_state_ready = 7;

	// Resolve a task's function descriptor: the node's own entry for slot 8, otherwise that slot of the node's function table.
	// Return the descriptor's guest entry address, or zero if any required word is unreadable.
	static u32 resolve_task(u32 node, u32 slot) noexcept
	{
		if (!node || !vm::check_addr(node, vm::page_readable, 0x30))
			return 0;
		u32 descriptor = slot == 8 ? +vm::read32(node + 0x2c) : 0u;
		if (!descriptor)
		{
			const u32 table = vm::read32(node);
			if (!table || !vm::check_addr(table, vm::page_readable, slot + 4))
				return 0;
			descriptor = vm::read32(table + slot);
		}
		if (!descriptor || !vm::check_addr(descriptor, vm::page_readable, 8))
			return 0;
		return vm::read32(descriptor);
	}
	void hook_event::player_draw_gate()
	{
		// Verdicts use the corrected guest state: 0 = eligible, 1 = RNG-consuming model path (value 3), 2 = unknown object type,
		// 3 = unreadable data. Live frames count would-be vetoes without suppressing the draw.
		if (address == 0x2649a8 && c.gate_player_draw && (skip || !replay))
		{
			const auto word = [](u32 a, u32& v)
			{
				if (!a || !vm::check_addr(a, vm::page_readable, 4))
					return false;
				v = vm::read32(a);
				return true;
			};
			const u32 self = static_cast<u32>(ppu.gpr[3]);
			u32 vptr = 0, value = 0, p1 = 0, p2 = 0;
			u32 verdict = 3;
			if (!word(self, vptr))
				verdict = 3;
			else if (vptr == game_address::fighter_model_class)
				verdict = word(self + 0x50, value) ? (static_cast<s32>(value) != 3 ? 0 : 1) : 3;
			else if (vptr == game_address::fighter_model_alternate_class)
				verdict = word(0x469dbc, p1) && word(p1 + 4, p2) && vm::check_addr(p2 + 0x12, vm::page_readable, 2) ? (static_cast<s16>(static_cast<u16>(vm::read16(p2 + 0x12))) != 3 ? 0 : 1) : 3;
			else
				verdict = 2;
			if (!replay)
			{
				c.gate_player_live_calls++;
				if (verdict)
				{
					c.gate_player_live_would_veto[verdict]++;
					if (c.gate_player_first_live_veto_tick == 0xffffffffu)
						c.gate_player_first_live_veto_tick = current_tick.load(std::memory_order_relaxed);
				}
			}
			else if (!verdict)
				c.gate_player_skipped++;
			else
			{
				skip = false;
				c.gate_player_vetoed++;
				c.skip_vetoed++;
				c.gate_player_veto_reason[verdict]++;
			}
		}
	}

	void hook_event::effects_draw_gate()
	{
		if (address == 0x9f8d0 && c.gate_effects_draw && (skip || !replay))
		{
			const auto word = [](u32 a, u32& v)
			{
				if (!a || !vm::check_addr(a, vm::page_readable, 4))
					return false;
				v = vm::read32(a);
				return true;
			};
			const u32 self = static_cast<u32>(ppu.gpr[3]);
			u32 vptr = 0, i = 0, w1 = 0, w2 = 0;
			u32 verdict = 3;
			if (!word(self, vptr))
				verdict = 3;
			else if (vptr != game_address::effect_emitter_class)
				verdict = 2;
			else if (!word(self + 0x5c, i) || i > 15)
				verdict = 3;
			else if (!word(game_address::effect_emitter_rates + 16 * i, w1) || !word(game_address::effect_emitter_rates + 16 * i + 0x100, w2))
				verdict = 3;
			else
				verdict = (w1 == 2u || w2 == 2u) ? 1 : 0;
			if (!replay)
			{
				c.gate_effects_live_calls++;
				if (verdict)
					c.gate_effects_live_would_veto[verdict]++;
			}
			else if (!verdict)
				c.gate_effects_skipped++;
			else
			{
				skip = false;
				c.gate_effects_vetoed++;
				c.skip_vetoed++;
				c.gate_effects_veto_reason[verdict]++;
			}
		}
	}

	void hook_event::camera_gate()
	{
		if (!replay && address == 0x260d44 && c.gate_stage_camera && (!vm::check_addr(game_address::stage_camera_mode, vm::page_readable, 4) || vm::read32(game_address::stage_camera_mode) == 2u))
		{
			if (!c.gate_stage_live_mode2++)
				c.gate_stage_first_mode2_tick = current_tick.load(std::memory_order_relaxed);
		}
		if (skip && address == 0x260d44 && c.gate_stage_camera)
		{
			const bool forced = force_camera_draw();
			// Stage 34's layer sets fog before drawing and clears it afterward.
			// Keep those render-state updates through corrections so the next visible frame has the same fog state.
			constexpr u32 stage = pbd::supported_game::stage_address, fog_stage = 34;
			if (!forced && vm::check_addr(game_address::stage_camera_mode, vm::page_readable, 4) && vm::read32(game_address::stage_camera_mode) != 2u &&
				vm::check_addr(stage, vm::page_readable, 4) && vm::read32(stage) != fog_stage)
				c.gate_stage_skipped++;
			else
			{
				skip = false;
				c.gate_stage_vetoed++;
				c.skip_vetoed++;
			}
		}
	}

	void hook_event::fight_gate()
	{
		if (skip && !c.fight_skips.empty() && std::binary_search(c.fight_skips.begin(), c.fight_skips.end(), address))
		{
			// Read from the corrected state at the call: the scene, the update this tick ran and the one that runs next.
			constexpr u32 scene_word = pbd::supported_game::scene_address, current_update = game_address::current_phase, pending_update = game_address::pending_phase;
			const bool readable = vm::check_addr(scene_word, vm::page_readable, 4) && vm::check_addr(current_update, vm::page_readable, 8);
			const bool fight = readable && pbd::session_policy::fight_tick(vm::read32(scene_word), vm::read32(current_update), vm::read32(pending_update));
			if (fight)
				c.gate_fight_skipped++;
			else
			{
				skip = false;
				c.gate_fight_vetoed++;
				c.skip_vetoed++;
			}
		}
	}

	void hook_event::skip_unless()
	{
		if (skip && !c.skip_unless.empty())
		{
			for (const auto& [entry, word] : c.skip_unless)
				if (entry == address && (!vm::check_addr(word, vm::page_readable, 4) || vm::read32(word) != 0u))
				{
					skip = false;
					c.skip_vetoed++;
					break;
				}
		}
	}

	void hook_event::task_dispatch()
	{
		for (const auto& site : c.tasks.sites())
		{
			if (site.first != address)
				continue;
			task = resolve_task(static_cast<u32>(ppu.gpr[3]), site.second);
			task_slot = site.second;
			if (!skip && replay && can_skip && task && c.tasks.permits_skip(task))
				skip = true;
			else if (!skip && replay && !can_skip && task && c.tasks.permits_skip(task))
				c.probe.note_ignored_skip();
			break;
		}
	}

	void hook_event::skip_guard()
	{
		if (c.skip_guard_record)
		{
			const bool candidate = std::binary_search(universal_skip_entries.begin(), universal_skip_entries.end(), address);
			const u32 sp = static_cast<u32>(ppu.gpr[1]), lr = static_cast<u32>(ppu.lr), node = static_cast<u32>(ppu.gpr[3]);
			if (!replay)
			{
				skip_guard_history::tls_state tls{};
				const u32 r13 = static_cast<u32>(ppu.gpr[13]);
				const bool read = vm::try_access(r13 - random_tls::seed_before_r13, tls.data(), 4, false) &&
				                  vm::try_access(r13 + random_tls::flag_after_r13, tls.data() + 4, 1, false) && vm::try_access(r13 + random_tls::words_after_r13, tls.data() + 5, 132, false) &&
				                  (!candidate || (node && vm::check_addr(node, vm::page_readable, 4)));
				const u32 core = address == random_core::c_library ? 1u : address == random_core::passed_state ? 2u : address == random_core::twister ? 4u : 0u;
				c.guard_history.observe(address, lr, node, sp, candidate, core, read, tls, taint_skip_guard());
			}
			if (c.skip_guard)
			{
				// This mode authorizes ONLY its own guarded entry set, and never bypasses a refusal
				// through the FN_SKIP/FN_SKIP_TASKS lists. Live execution always stays unmodified.
				skip = false;
				if (replay && can_skip && candidate && std::binary_search(c.guard_entries.begin(), c.guard_entries.end(), address))
				{
					const auto why = c.guard_history.allow(current_tick.load(), {address, lr, node}, sp, skip_guard_history_missing());
					skip = why == skip_guard_history::allowed;
				}
			}
		}
	}

	void hook_event::wait_resources()
	{
		if ((address == 0x9a884 || address == 0x1ebe1c) && c.blocking_loads && !replay)
		{
			// Deterministic loading (see config::blocking_loads). Only outside the battle (16 / 17).
			const u32 scene = vm::check_addr(pbd::supported_game::scene_address, vm::page_readable, 4) ? +vm::read32(pbd::supported_game::scene_address) : 17u;
			if (scene != 17u && scene != 16u)
			{
				const auto from = std::chrono::steady_clock::now();
				const auto until = from + std::chrono::seconds(3);
				bool unlocked = false, timed_out = false;
				for (;;)
				{
					bool ready = true;
					if (address == 0x9a884)
					{
						const auto sema = idm::check_unlocked<lv2_obj, lv2_sema>(static_cast<u32>(ppu.gpr[3]));
						ready = !sema || sema->val.load() > 0;
					}
					else
					{
						const u32 cmd = static_cast<u32>(ppu.gpr[3]);
						ready = !vm::check_addr(cmd + 1, vm::page_readable, 1) || vm::read8(cmd + 1) != 2;
					}
					if (ready)
						break;
					if (std::chrono::steady_clock::now() >= until)
					{
						timed_out = true;
						break;
					}
					if (!unlocked)
					{
						vm::temporary_unlock(ppu);
						unlocked = true;
					}
					std::this_thread::sleep_for(std::chrono::microseconds(200));
				}
				if (timed_out)
					pbd_fn_log.error("session blocking load: wait at 0x%x timed out (scene %u, tick %u)", address, scene, current_tick.load());
			}
		}
	}

	void hook_event::session_exit_gate()
	{
		if (address == pbd::session_policy::slot_step_start || address == pbd::session_policy::second_slot_step_start)
		{
			// Session exit gate: the last readiness test of scene 12 or scene 8. Reaching it means every earlier test
			// passed, so a ready slot ends the screen this tick.
			const u32 scene = vm::check_addr(pbd::supported_game::scene_address, vm::page_readable, 4) ? +vm::read32(pbd::supported_game::scene_address) : 0u;
			const u32 id = static_cast<u32>(ppu.gpr[4]);
			if (scene == (address == pbd::session_policy::slot_step_start ? 12u : 8u) && id <= 0xc6 && vm::check_addr(0x46e63c, vm::page_readable, 4))
			{
				const u32 entry = +vm::read32(0x46e63c) + 8 * id;
				const u32 node = vm::check_addr(entry, vm::page_readable, 8) ? +vm::read32(entry) : 0u;
				if (node && vm::check_addr(node, vm::page_readable, 0x4c) && +vm::read32(node + gate_node_serial) == +vm::read32(entry + 4) && +vm::read32(node + gate_node_state) == gate_state_ready)
				{
					u32 none = 0;
					gate_ready_tick.compare_exchange_strong(none, current_tick.load() + 1);
					if (gate_hold.load())
					{
						// Only the owner thread runs the screen and every state transition, so masking the word for this one call
						// is invisible to anything else; the probe after the call puts the ready state back.
						vm::write32(node + gate_node_state, 0x107u);
						c.gate_node = node;
						pbd_fn_log.warning("session exit gate: scene %u held at tick %u (slot 0x%x ready since tick %u)", scene, current_tick.load(), id, gate_ready_tick.load() - 1);
					}
				}
			}
		}
	}

	void hook_event::clear_exit_gate()
	{
		if ((address == pbd::session_policy::slot_step_end || address == pbd::session_policy::second_slot_step_end) && c.gate_node)
		{
			vm::write32(c.gate_node + gate_node_state, gate_state_ready);
			c.gate_node = 0;
		}
	}

	void hook_event::early_flush()
	{
		if (address == 0x34b9d8 && (replay ? flush_replayed_frames() : c.early_flush_live))
		{
			// Publish PUT after the flip tail so the renderer draws while the guest waits for the next vblank;
			// re-execution counts flip completions in sys_rsx.cpp.
			const u32 holder = vm::check_addr(0x46ff28, vm::page_readable, 4) ? +vm::read32(0x46ff28) : 0u;
			const u32 ctx = holder && vm::check_addr(holder, vm::page_readable, 4) ? +vm::read32(holder) : 0u;
			const u32 cur = ctx && vm::check_addr(ctx, vm::page_readable, 12) ? +vm::read32(ctx + 8) : 0u;
			if (const auto render = rsx::get_current_renderer(); render && render->ctrl && cur >= 0x40100000u && cur < 0x40500000u && !(cur & 3) &&
																 render->iomap_table.get_addr(cur - 0x40100000u) == cur)
			{
				::pbd::present_pacing::frame_written_us.store(get_system_time(), std::memory_order_release);
				::pbd::present_pacing::frame_vblank_us.store(::pbd::present_pacing::vblank_us.load(std::memory_order_acquire),
					std::memory_order_release);
				render->ctrl->put = cur - 0x40100000u;
				c.early_flushes++;
			}
			else
				c.early_flush_refused++;
		}
	}

#ifdef PBD_DIAGNOSTIC_BUILD
	bool force_camera_draw() noexcept
	{
		auto& t = cfg().test;
		const bool forced = t.stage_camera_force && (++t.stage_camera_calls % t.stage_camera_force) == 0;
		if (forced)
			t.stage_camera_forced++;
		return forced;
	}

	bool taint_skip_guard() noexcept
	{
		return cfg().test.skip_guard_taint;
	}

	bool skip_guard_history_missing() noexcept
	{
		return cfg().test.skip_guard_missing;
	}

	bool flush_replayed_frames() noexcept
	{
		return cfg().test.flush_replayed;
	}
#endif

} // namespace pbd::fn_hook::detail
