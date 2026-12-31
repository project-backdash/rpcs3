#include "stdafx.h"
#include "pbd_function_hook_event.h"
#include "Emu/PBD/emulator/display/pbd_present_pacing.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_rematch.h"
#include "Emu/RSX/RSXThread.h"

#include <algorithm>

namespace pbd::fn_hook::detail
{
	// A resource slot's state word: ready, and the value that makes the game's readiness test answer no.
	static constexpr u32 slot_state = 0x48, slot_ready = 7, slot_held = 0x107;
	static constexpr u32 last_slot = 0xc6;

	// A resource slot, looked up in the game's table of weak handles.
	struct slot_lookup
	{
		bool readable = false; // the table's entry
		u32 node = 0;          // 0 for an empty handle, or one whose node now belongs to another resource
		bool ready = false;
	};
	static slot_lookup find_slot(u32 id)
	{
		constexpr u32 serial = 0xc;
		const u32 table = word_or(game_address::weak_handle_table_toc_slot, 0);
		const u32 entry = table + 8u * id;
		if (!table || table > 0xfffffff8u - 8u * id || !vm::check_addr(entry, vm::page_readable, 8))
			return {};
		const u32 node = +vm::read32(entry);
		const bool valid = node && vm::check_addr(node, vm::page_readable, 0x4c) && +vm::read32(node + serial) == +vm::read32(entry + 4);
		if (!valid)
			return {.readable = true};
		return {.readable = true, .node = node, .ready = +vm::read32(node + slot_state) == slot_ready};
	}

	// What a skipped draw of a fighter would leave out, as the corrected guest state tells. The numbers are the report's.
	enum player_draw_verdict : u32
	{
		only_draws = 0,
		draws_random_numbers = 1, // the model's path 3
		unknown_model = 2,
		unreadable_model = 3
	};
	static player_draw_verdict judge_player_draw(u32 model)
	{
		constexpr u32 random_path = 3;
		const auto word = [](u32 a, u32& v)
		{
			if (!a || !vm::check_addr(a, vm::page_readable, 4))
				return false;
			v = vm::read32(a);
			return true;
		};
		u32 model_class = 0, path = 0;
		if (!word(model, model_class))
			return unreadable_model;
		if (model_class == game_address::fighter_model_class)
		{
			if (!word(model + 0x50, path))
				return unreadable_model;
		}
		else if (model_class == game_address::fighter_model_alternate_class)
		{
			u32 owner = 0, paths = 0;
			if (!word(game_address::alternate_model_toc_slot, owner) || !word(owner + 4, paths) || !vm::check_addr(paths + 0x12, vm::page_readable, 2))
				return unreadable_model;
			path = +vm::read16(paths + 0x12);
		}
		else
			return unknown_model;
		return path == random_path ? draws_random_numbers : only_draws;
	}

	void hook_event::player_draw_gate()
	{
		if (!skip || address != session_sites.player_draw || !c.gate_player_draw)
			return;
		const auto verdict = judge_player_draw(static_cast<u32>(ppu.gpr[3]));
		if (verdict == only_draws)
		{
			recorded.gate_player_skipped++;
			return;
		}
		skip = false;
		recorded.gate_player_vetoed++;
		recorded.skip_vetoed++;
		recorded.gate_player_veto_reason[verdict]++;
	}

	void hook_event::camera_gate()
	{
		if (!skip || address != session_sites.stage_camera_draw || !c.gate_stage_camera)
			return;
		// In mode 2 the draw writes cache keys that the next live frame reads. An unreadable mode counts as that one.
		constexpr u32 cache_mode = 2;
		const bool writes_cache = word_or(game_address::stage_camera_mode, cache_mode) == cache_mode;
		// Stage 34's layer sets fog before drawing and clears it afterward.
		// Keep those render-state updates through corrections so the next visible frame has the same fog state.
		constexpr u32 fog_stage = 34;
		const bool sets_fog = word_or(pbd::supported_game::stage_address, fog_stage) == fog_stage;
		if (!writes_cache && !sets_fog)
		{
			recorded.gate_stage_skipped++;
			return;
		}
		skip = false;
		recorded.gate_stage_vetoed++;
		recorded.skip_vetoed++;
	}

	void hook_event::fight_gate()
	{
		if (skip && !c.fight_skips.empty() && std::binary_search(c.fight_skips.begin(), c.fight_skips.end(), address))
		{
			// Read from the corrected state at the call: the scene, the update this tick ran and the one that runs next.
			constexpr u32 scene_word = pbd::supported_game::scene_address;
			constexpr u32 current_update = game_address::current_phase;
			constexpr u32 pending_update = game_address::pending_phase;
			const bool readable = vm::check_addr(scene_word, vm::page_readable, 4) && vm::check_addr(current_update, vm::page_readable, 8);
			const bool fight = readable && pbd::supported_game::fight_tick(vm::read32(scene_word), vm::read32(current_update), vm::read32(pending_update));
			if (!fight)
			{
				skip = false;
				recorded.skip_vetoed++;
			}
		}
	}

	// The code around the readiness test before a scene change is the supported game's.
	static bool readiness_code_known()
	{
		static constexpr code_digest::site<9> continuation{{game_code::readiness_test, 0x273a30, 0x273abc, 0x2734c0, 0x2734c4, 0x2734d0,
															   0x5b23c, 0x5b244, 0x5b248},
			code_digest::parse("89b5400e67397c21462e8fdbcb92badf4cd0548aa8a5f52f8b1f284369b61a63")};
		const auto readable = [](const pbd::supported_game::address_span& code)
		{
			return vm::check_addr(code.begin, vm::page_readable, code.end - code.begin);
		};
		return std::all_of(game_code::readiness_code.begin(), game_code::readiness_code.end(), readable) && pbd::guest_code::matches(continuation);
	}

	// VS mode is loading, and no other scene waits.
	static bool loading_versus()
	{
		using namespace pbd::supported_game;
		return word_or(scene_address, scene::none) == scene::mode_init && word_or(subscene_address, ~0u) == scene::nothing_pending &&
		       word_or(game_mode_address, 0) == versus_mode;
	}

	// Holds only the last weak-handle readiness test before the resource load request; the guest callback that sets the
	// slot's ready state keeps running.
	std::optional<hook_action> hook_event::vs_gate()
	{
		if (address != game_code::readiness_test)
			return {};
		const u32 spectator_init = spectator_vs_init_gate.load(std::memory_order_acquire);
		const bool rematch_init = rematch_vs_init_gate.load(std::memory_order_acquire);
		if ((!spectator_init && !rematch_init) || static_cast<u32>(ppu.lr) != game_code::readiness_before_scene)
			return {};
		const u32 id = static_cast<u32>(ppu.gpr[4]);
		if (!can_skip || id > last_slot || !readiness_code_known() || !loading_versus())
		{
			pbd_fn_log.error("VS init gate: continuation readiness call or VS scene changed");
			return refuse();
		}
		const bool spectator_waits = spectator_init == 1;
		if (spectator_waits || rematch_init)
		{
			// An absent/stale weak handle follows the ordinary predicate, including its cleanup.
			const auto slot = find_slot(id);
			if (!slot.readable)
				return refuse();
			const auto gate = pbd::rematch::gate_resource(rematch_init, spectator_waits, slot.node != 0, slot.ready, gate_hold.load(std::memory_order_acquire));
			if (gate.announce)
			{
				u32 none = 0;
				gate_ready_tick.compare_exchange_strong(none, current_tick.load() + 1);
			}
			if (gate.hold)
			{
				// While the hold lasts the emulator answers this check itself (not ready). The check has no side effects,
				// and the title's resource callbacks keep running.
				ppu.gpr[3] = 0;
				return hook_action::skip;
			}
		}
		// Release through the original predicate; never supply a ready result or resource state.
		return {};
	}

	// While the session holds a round's result screen, the exit test hears that the copying fighter's next style is not
	// loaded, and the screen stays as on a slower PC. The loads go on.
	std::optional<hook_action> hook_event::style_gate()
	{
		if (address != game_address::style_ready_test || !gate_hold.load(std::memory_order_acquire) ||
			std::ranges::find(game_address::style_ready_returns, static_cast<u32>(ppu.lr)) == game_address::style_ready_returns.end())
			return {};
		if (!can_skip)
			return refuse();
		ppu.gpr[3] = 0;
		return hook_action::skip;
	}

	void hook_event::session_exit_gate()
	{
		if (address == session_sites.slot_step_start || address == session_sites.second_slot_step_start)
		{
			// Session exit gate: the last readiness test of the load before the battle or of the load before the VS screen.
			// Reaching it means every earlier test passed, so a ready slot ends the screen this tick.
			const u32 scene = word_or(pbd::supported_game::scene_address, pbd::supported_game::scene::none);
			const u32 id = static_cast<u32>(ppu.gpr[4]);
			const u32 gated =
				address == session_sites.slot_step_start ? pbd::supported_game::scene::pre_battle_load : pbd::supported_game::scene::pre_vs_load;
			const auto slot = scene == gated && id <= last_slot ? find_slot(id) : slot_lookup{};
			if (slot.ready)
			{
				u32 none = 0;
				gate_ready_tick.compare_exchange_strong(none, current_tick.load() + 1);
				if (gate_hold.load())
				{
					// Only the owner thread runs the screen and every state transition, so masking the word for this one call
					// is invisible to anything else; the probe after the call puts the ready state back.
					vm::write32(slot.node + slot_state, slot_held);
					running.gate_node = slot.node;
					pbd_fn_log.warning("session exit gate: scene %u held at tick %u (slot 0x%x ready since tick %u)", scene, current_tick.load(), id,
						gate_ready_tick.load() - 1);
				}
			}
		}
	}

	void hook_event::clear_exit_gate()
	{
		if ((address == session_sites.slot_step_end || address == session_sites.second_slot_step_end) && running.gate_node)
		{
			vm::write32(running.gate_node + slot_state, slot_ready);
			running.gate_node = 0;
		}
	}

	void hook_event::early_flush()
	{
		if (address == game_code::flip_tail && !replay && c.early_flush_live)
		{
			// Publish PUT after the flip tail so the renderer draws while the guest waits for the next vblank;
			// re-execution counts flip completions in sys_rsx.cpp.
			const u32 holder = word_or(game_address::gcm_context_toc_slot, 0);
			const u32 ctx = holder ? word_or(holder, 0) : 0u;
			const u32 cur = ctx && vm::check_addr(ctx, vm::page_readable, 12) ? +vm::read32(ctx + 8) : 0u;
			constexpr u32 buffer = game_address::io_command_buffer;
			if (const auto render = rsx::get_current_renderer(); render && render->ctrl && cur >= buffer && cur < game_address::io_command_buffer_end &&
																 !(cur & 3) && render->iomap_table.get_addr(cur - buffer) == cur)
			{
				pbd::present_pacing::frame_written_us.store(get_system_time(), std::memory_order_release);
				pbd::present_pacing::frame_vblank_us.store(pbd::present_pacing::vblank_us.load(std::memory_order_acquire),
					std::memory_order_release);
				render->ctrl->put = cur - buffer;
				recorded.early_flushes++;
			}
			else
				recorded.early_flush_refused++;
		}
	}

} // namespace pbd::fn_hook::detail
