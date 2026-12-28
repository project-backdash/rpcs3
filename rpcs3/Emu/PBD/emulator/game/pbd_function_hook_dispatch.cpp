#include "stdafx.h"
#include "pbd_function_hook_event.h"
#include "Emu/PBD/emulator/match/pbd_versus_native.h"
#include "Emu/PBD/emulator/practice/pbd_practice_paint.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/emulator/customs/pbd_custom_editor.h"
#include "Emu/PBD/emulator/customs/pbd_fight_money_native.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/replay/pbd_replay_entry.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/PBD/emulator/game/pbd_game_lifecycle.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/replay/pbd_live_replay.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/rollback/pbd_session_hooks.h"
#include "Emu/PBD/emulator/session/pbd_boot_request.h"
#include "Emu/IdManager.h"
#include "Emu/RSX/RSXThread.h"

#include <algorithm>
#include <chrono>

namespace pbd::fn_hook::detail
{
	hook_action hook_event::refuse() noexcept
	{
		ppu.state += cpu_flag::exit;
		return hook_action::fatal;
	}

	std::optional<hook_action> hook_event::admit()
	{
		if (address == pbd::supported_game::boundary_pc)
			if (const auto action = setup_save())
				return action;
		if (!frame_boundaries())
			return refuse();
		observe_screens();
		return enter_replay();
	}

	bool hook_event::frame_boundaries()
	{
		pbd::fight_money::boundary(ppu, address);
		return pbd::custom_editor::boundary(ppu, address) && pbd::versus::frame_boundary(ppu, address);
	}

	void hook_event::observe_screens()
	{
		pbd::practice::native::frame_event(ppu, address);
		if (address == pbd::rank_screens::after_battle_setup || address == pbd::rank_screens::after_match_bookkeeping)
			pbd::rank_screens::event(ppu, address);
	}

	std::optional<hook_action> hook_event::enter_replay()
	{
		const auto entry = pbd::replay_entry::enter(pbd::replay_entry::context{ppu, address},
			pbd::direct_match::function_event, pbd::live_replay::function_event, pbd::boot_request::event);
		if (entry == pbd::replay_entry::refusal::direct_replay)
		{
			pbd_fn_log.fatal("Direct replay match entry refused at 0x%x", address);
			return refuse();
		}
		if (entry == pbd::replay_entry::refusal::boot_request)
		{
			pbd_fn_log.fatal("The direct boot was refused at 0x%x: %s", address, pbd::boot_request::failure());
			return refuse();
		}
		return {};
	}

	void hook_event::trace_render()
	{
		// At the cellGcmSetFlip stub the write pointer read here is the DRIVER_QUEUE command's address or the start of
		// a NOP/JUMP chain to it; the RSX proves which.
		if (address == game_code::set_flip && pbd::frame_presentation::queue_tags_enabled())
		{
			const u32 gcm = static_cast<u32>(ppu.gpr[3]);
			const bool readable = gcm && vm::check_addr(gcm, vm::page_readable, 12);
			const u32 begin = readable ? +vm::read32(gcm) : 0u;
			const u32 end = readable ? +vm::read32(gcm + 4) : 0u;
			const u32 current = readable ? +vm::read32(gcm + 8) : pbd::frame_presentation::frame_tag_queue::no_address;
			const u32 callback = gcm ? word_or(gcm + 12, 0) : 0u;
			const auto tag = pbd::frame_presentation::render_tokens.register_flip(ppu.id, ppu.id == pbd::supported_game::main_ppu_id,
				static_cast<u32>(ppu.gpr[4]), current, begin, end, gcm, callback);
			// The RSX positions are read for the frame-tag trace alone.
			if (pbd::frame_presentation::tag_trace::get().active())
			{
				const auto render = rsx::get_current_renderer();
				const u32 get = render && render->ctrl ? +render->ctrl->get : 0u;
				const u32 put = render && render->ctrl ? +render->ctrl->put : 0u;
				pbd::frame_presentation::tag_trace::get().produce(tag, ppu.id, pbd::supported_game::main_ppu_id,
					begin, end, current, get, put);
			}
		}
		// Everything this block reads is for the frame-tag trace alone.
		if ((address == game_code::flip_tail || address == game_code::present_end) && pbd::frame_presentation::queue_tags_enabled() &&
			pbd::frame_presentation::tag_trace::get().active())
		{
			const u64 context = ppu.id == pbd::supported_game::main_ppu_id ? pbd::frame_presentation::logical_context.load(std::memory_order_acquire) : ~u64{0};
			const u32 holder = word_or(game_address::gcm_context_toc_slot, 0);
			const u32 gcm = holder ? word_or(holder, 0) : 0u;
			const u32 begin = gcm && vm::check_addr(gcm, vm::page_readable, 12) ? +vm::read32(gcm) : 0u;
			const u32 end = gcm && vm::check_addr(gcm, vm::page_readable, 12) ? +vm::read32(gcm + 4) : 0u;
			const u32 current = gcm && vm::check_addr(gcm, vm::page_readable, 12) ? +vm::read32(gcm + 8) : 0u;
			const auto render = rsx::get_current_renderer();
			const u32 get = render && render->ctrl ? +render->ctrl->get : 0u;
			const u32 put = render && render->ctrl ? +render->ctrl->put : 0u;
			pbd::frame_presentation::tag_trace::get().phase(address == game_code::flip_tail ? "flip_tail" : "present_end",
				ppu.id, pbd::supported_game::main_ppu_id, pbd::frame_presentation::logical_boundary.load(std::memory_order_acquire),
				context, begin, end, current, get, put);
		}
	}

	std::optional<hook_action> hook_event::owner_entry()
	{
		if (ppu.id != pbd::supported_game::main_ppu_id)
		{
			recorded.probe.note_foreign();
			return hook_action::continue_guest;
		}
		// This owner-scoped live paint suppression is independent of replay skipping and RNG restore.
		pbd::game_lifecycle::placement_phase(ppu, address);
		if (pbd::custom_editor::suppress_profile_paint(ppu, address) || pbd::practice::paint::suppress_paint(ppu, address))
			return hook_action::skip;
		replay = g_pbd_replay_frame.load(std::memory_order_relaxed); // the whole re-executed frame
		note_select_screen(ppu, address, replay);
		skip = replay && !c.skip.empty() && std::binary_search(c.skip.begin(), c.skip.end(), address);
		return {};
	}

	std::optional<hook_action> hook_event::character_policy()
	{
		const auto character_action = pbd::character_rule::event(ppu, address, can_skip);
		if (character_action == pbd::character_rule::action::refused)
			return refuse();
		if (character_action == pbd::character_rule::action::skip)
			return hook_action::skip;
		return {};
	}

	void probe_capture::record(ppu_thread& ppu, u32 address, bool replay, bool skip)
	{
		m_calls++;
		m_skips += skip;
		if (m_max_events)
		{
			const auto now = hook_clock::now();
			if (!m_origin_set)
			{
				m_origin = now;
				m_origin_set = true;
			}
			if (m_used < m_events.size())
			{
				auto& row = m_events[m_used++];
				row.address = address;
				row.tick = current_tick.load(std::memory_order_relaxed);
				row.flags = (replay ? 1u : 0u) | (skip ? 2u : 0u);
				row.ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_origin).count());
				const auto values = hook_experiments::row_values(ppu);
				row.reg0 = values[0];
				row.reg1 = values[1];
			}
			else
			{
				m_overflow = true;
			}
		}
	}

	// The handlers run in this order at every probe; hook_event's declaration says at which address each of them acts. One
	// that returns an action ends the event: no later handler sees it, and the probe record does not count it. The comments
	// name the places where the order matters; the other handlers act at addresses of their own or only watch.
	hook_action hook_event::run()
	{
		// First, because it holds the thread for a setup save and stops a refused game before anything else has acted.
		if (const auto action = admit())
			return *action;
		// These two serve every guest thread, so they stand before owner_entry, which ends the event for all but the main one.
		trace_render();
		detail::voice_actions(ppu, address);
		// Sets replay, and skip from the list of routines a re-executed frame leaves out. Everything below reads them.
		if (const auto action = owner_entry())
			return *action;
		if (pbd::throw_break::is_input_hook(address) && g_fxo->is_init<pbd::rollback_session>())
			g_fxo->get<pbd::rollback_session>().throw_break_probe(ppu, address);
		if (address == pbd::supported_game::gpu_load_probe && g_fxo->is_init<pbd::rollback_session>())
			ppu.gpr[3] = g_fxo->get<pbd::rollback_session>().gpu_elapsed_time(ppu, ppu.gpr[3]);
		// The gates only take back a skip that came from the list.
		player_draw_gate();
		camera_gate();
		fight_gate();
		hook_experiments::gates(*this);
		// Whether this probe was compiled with a way around its routine. The three handlers below ask for it.
		can_skip = c.configured().sites().has_skip_path(address);
		if (const auto action = character_policy())
			return *action;
		if (const auto action = vs_gate())
			return *action;
		// The last step that may change skip.
		hook_experiments::skips(*this);
		random_event random{random_runtime(), ppu, address, replay};
		random.inspect_mt();
		session_exit_gate();
		random.seed_mobs();
		random.seed_stage();
		clear_exit_gate();
		random.reseed_match();
		early_flush();
		recorded.probe.record(ppu, address, replay, skip);
		return skip ? hook_action::skip : hook_action::continue_guest;
	}

#ifdef PBD_DIAGNOSTIC_BUILD
	// Stage steering reads the select screen's work and player records from its live input call.
	void note_select_screen(ppu_thread& ppu, u32 address, bool replay) noexcept
	{
		auto& t = cfg().test;
		if (t.steer_stage && !replay && address == pbd::hidden_selection::select_input &&
			static_cast<u32>(ppu.lr) == pbd::hidden_selection::select_input_return)
		{
			t.select_work = static_cast<u32>(ppu.gpr[3]);
			t.select_players = static_cast<u32>(ppu.gpr[4]);
		}
	}
#endif
} // namespace pbd::fn_hook::detail
