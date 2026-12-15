#include "stdafx.h"
#include "pbd_function_hook_event.h"
#include "Emu/PBD/emulator/match/pbd_versus_native.h"
#include "Emu/PBD/emulator/practice/pbd_practice_paint.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/emulator/customs/pbd_custom_editor.h"
#include "Emu/PBD/emulator/customs/pbd_fight_money_native.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/Memory/vm_locking.h"
#include "Emu/System.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_setup_capture_record.h"
#include "Utilities/File.h"

#include <chrono>
#include <filesystem>
#include <thread>

namespace pbd::fn_hook::detail
{
	namespace
	{
		using namespace pbd::setup_capture;

		struct save_reply
		{
			std::atomic<save_answer> answer{save_answer::pending};
			std::string open_hle;
		};

		std::uint64_t capture_ms()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		// A separate setup record also covers scripted left/right captures. Queue disk I/O off the held PPU.
		// "admitted" confirms the boundary checks; setup must still confirm the savestate was written.
		void capture_record(retry_budget snapshot, std::string open_hle, std::string status)
		{
			Emu.CallFromMainThread([snapshot, open_hle = std::move(open_hle), status = std::move(status)]()
				{
					const auto verification = pbd::configuration::current().path("PBD_FIRST_RUN_VERIFY_PATH");
					if (verification.empty())
						return;
					auto path = verification;
					path += ".setup-capture.json";
					const auto utf8 = path.u8string();
					const auto record = save_record(snapshot, open_hle, status);
					const auto text = pbd::json::detail::serialize(record) + '\n';
					if (fs::file out(std::string(utf8.begin(), utf8.end()), fs::rewrite); !out || out.write_checked(text.data(), text.size()) != text.size())
						pbd_fn_log.error("Setup checkpoint: could not write the save admission record.");
					// The PPU cannot overwrite verification after a terminal answer. Retry rows use only the sidecar,
				    // because the next boundary can be checking/writing its candidate concurrently with this callback.
					if (status != "retry")
					{
						const auto original = pbd::json::detail::read_text(verification);
						if (original.value)
						{
							const auto updated = verification_with_save_record(*original.value, record);
							if (updated.value)
							{
								const auto name = verification.u8string();
								if (fs::file out(std::string(name.begin(), name.end()), fs::rewrite);
									!out || out.write_checked(updated.value->data(), updated.value->size()) != updated.value->size())
									pbd_fn_log.error("Setup checkpoint: could not update the verification admission record.");
							}
						}
					}
				});
		}
	} // namespace

	std::optional<hook_action> hook_event::admit()
	{
		// A setup checkpoint holds the main thread at the per-frame boundary, so a fatal answer returns without running
		// it and a restored game meets the boundary first.
		if (address == pbd::supported_game::boundary_pc && ppu.id == pbd::supported_game::main_ppu_id && ppu.cia == pbd::supported_game::boundary_pc &&
			ppu.lr == pbd::supported_game::boundary_lr && ppu.gpr[2] == pbd::supported_game::toc && !pbd::practice::native::in_native_call() &&
			pbd::setup_capture::take(static_cast<u64>(Emu.GetEmulationIdentifier())))
		{
			using namespace pbd::setup_capture;
			auto& budget = pbd::setup_capture::budget();
			const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			static std::string last_open_hle;
			const auto end_capture = [&](std::string_view failure)
			{
				capture_record(budget, last_open_hle, std::string(failure));
				pbd_fn_log.error("Setup checkpoint: %s; refusal %s; open HLE %s; boundaries %u; refusals %u.",
					failure, reason(budget.last_refusal), last_open_hle, budget.boundaries, budget.refusals);
				Emu.CallFromMainThread([]()
					{
						Emu.Kill(true, false);
					});
				ppu.state += cpu_flag::exit;
				return hook_action::fatal;
			};
			if (!budget.begin(capture_ms()))
				return end_capture(budget.failure());
			if (budget.boundaries == 1)
				last_open_hle.clear();
			// Recheck every candidate boundary: the scene and options may have changed while the guest was released.
			if (!pbd::setup_capture::confirm(ppu.cia, static_cast<u32>(ppu.lr)))
				return end_capture("setup_checkpoint_boundary_check_failed");
			auto reply = std::make_shared<save_reply>();
			Emu.CallFromMainThread([reply, snapshot = budget, previous_hle = last_open_hle]()
				{
					// Setup stops after saving. Let no-GUI shutdown clear the reset object map before Qt exits.
					Emu.Kill(true, true, nullptr, [reply, snapshot, previous_hle](save_answer answer, std::string open_hle)
						{
							// The accepted record is queued before Kill schedules the actual stop and serialization.
							if (answer == save_answer::accepted)
								capture_record(snapshot, previous_hle, "admitted");
							reply->open_hle = std::move(open_hle);
							reply->answer.store(answer, std::memory_order_release);
						});
				});
			vm::temporary_unlock(ppu);
			bool retrying = false;
			while (!(ppu.state & (cpu_flag::exit + cpu_flag::again)) && !Emu.IsStopped())
			{
				const auto answer = reply->answer.load(std::memory_order_acquire);
				if (answer != save_answer::pending && answer != save_answer::accepted)
				{
					last_open_hle = reply->open_hle;
					const auto action = budget.answer(answer, capture_ms());
					if (action == save_action::fail)
						return end_capture(budget.failure());
					pbd_fn_log.warning("Setup checkpoint: released boundary %u after %s; open HLE %s; retry at a later boundary.",
						budget.boundaries, reason(answer), last_open_hle);
					capture_record(budget, last_open_hle, "retry");
					pbd::setup_capture::retry(generation);
					retrying = true;
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			if (!retrying)
			{
				// An admitted save stops the thread at this position, as before.
				ppu.state += cpu_flag::exit;
				return hook_action::fatal;
			}
			// temporary_unlock set memory/wait flags; restore passive ownership before continuing this probe.
			if (ppu.test_stopped())
				return hook_action::fatal;
		}
		if (!pbd::fight_money::boundary(ppu, address) || !pbd::custom_editor::trial_boundary(ppu, address) ||
			!pbd::versus::frame_boundary(ppu, address))
		{
			ppu.state += cpu_flag::exit;
			return hook_action::fatal;
		}
		pbd::practice::native::frame_event(ppu, address);
		if (address == pbd::pick_transition::hook_pc)
			pbd::pick_transition::event(ppu);
		if (address == pbd::rank_screens::after_battle_setup || address == pbd::rank_screens::after_match_bookkeeping)
			pbd::rank_screens::event(ppu, address);
		const auto entry = pbd::replay_entry::enter(pbd::replay_entry::context{ppu, address},
			pbd_direct_match::function_event, pbd_live_replay::function_event, pbd::boot_request::event);
		if (entry == pbd::replay_entry::refusal::direct_replay)
		{
			pbd_fn_log.fatal("Direct replay match entry refused at 0x%x", address);
			ppu.state += cpu_flag::exit;
			return hook_action::fatal;
		}
		if (entry == pbd::replay_entry::refusal::boot_request)
		{
			pbd_fn_log.fatal("Native boot request refused at 0x%x; inspect its bounded witness", address);
			ppu.state += cpu_flag::exit;
			return hook_action::fatal;
		}
		if (voice_runtime().fatal_armed.load() && voice_runtime().fatal_generation.load() == static_cast<u64>(Emu.GetEmulationIdentifier()) &&
			voice_runtime().fatal_thread.load() == ppu.id)
		{
			voice_runtime().fatal_late_events.fetch_add(1);
			pbd_fn_log.fatal("fatal containment observed a late probe on thread 0x%x at 0x%x", ppu.id, address);
			ppu.state += cpu_flag::exit;
			return hook_action::fatal;
		}
		return {};
	}

	void hook_event::trace_render()
	{
		// At the cellGcmSetFlip stub the write pointer read here is the DRIVER_QUEUE command's address or the start of
		// a NOP/JUMP chain to it; the RSX proves which.
		if (address == 0x3c53a0 && pbd::frame_presentation::queue_tags_enabled())
		{
			const u32 gcm = static_cast<u32>(ppu.gpr[3]);
			const bool readable = gcm && vm::check_addr(gcm, vm::page_readable, 12);
			const u32 begin = readable ? +vm::read32(gcm) : 0u;
			const u32 end = readable ? +vm::read32(gcm + 4) : 0u;
			const u32 current = readable ? +vm::read32(gcm + 8) : pbd::frame_presentation::frame_tag_queue::no_address;
			const u32 callback = gcm && vm::check_addr(gcm + 12, vm::page_readable, 4) ? +vm::read32(gcm + 12) : 0u;
			const auto tag = pbd::frame_presentation::render_tokens.register_flip(ppu.id, ppu.id == pbd::supported_game::main_ppu_id,
				static_cast<u32>(ppu.gpr[4]), current, begin, end, gcm, callback);
			c.latest_flip_tag_sequence.store(tag.sequence, std::memory_order_release);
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
		if ((address == 0x34b9d8 || address == 0x34bb1c) && pbd::frame_presentation::queue_tags_enabled() &&
			pbd::frame_presentation::tag_trace::get().active())
		{
			const u64 context = ppu.id == pbd::supported_game::main_ppu_id ? pbd::frame_presentation::logical_context.load(std::memory_order_acquire) : ~u64{0};
			const u32 holder = vm::check_addr(0x46ff28, vm::page_readable, 4) ? +vm::read32(0x46ff28) : 0u;
			const u32 gcm = holder && vm::check_addr(holder, vm::page_readable, 4) ? +vm::read32(holder) : 0u;
			const u32 begin = gcm && vm::check_addr(gcm, vm::page_readable, 12) ? +vm::read32(gcm) : 0u;
			const u32 end = gcm && vm::check_addr(gcm, vm::page_readable, 12) ? +vm::read32(gcm + 4) : 0u;
			const u32 current = gcm && vm::check_addr(gcm, vm::page_readable, 12) ? +vm::read32(gcm + 8) : 0u;
			const auto render = rsx::get_current_renderer();
			const u32 get = render && render->ctrl ? +render->ctrl->get : 0u;
			const u32 put = render && render->ctrl ? +render->ctrl->put : 0u;
			pbd::frame_presentation::tag_trace::get().phase(address == 0x34b9d8 ? "flip_tail" : "present_end",
				ppu.id, pbd::supported_game::main_ppu_id, pbd::frame_presentation::logical_boundary.load(std::memory_order_acquire),
				context, begin, end, current, get, put);
		}
	}

	std::optional<hook_action> hook_event::owner_entry()
	{
		if (ppu.id != pbd::supported_game::main_ppu_id)
		{
			c.probe.note_foreign();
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
		{
			ppu.state += cpu_flag::exit;
			return hook_action::fatal;
		}
		if (character_action == pbd::character_rule::action::skip)
			return hook_action::skip;
		return {};
	}

	std::optional<hook_action> hook_event::vs_gate()
	{
		const u32 spectator_init = address == 0x2739f4 ? spectator_vs_init_gate.load(std::memory_order_acquire) : 0u;
		const bool rematch_init = address == 0x2739f4 && rematch_vs_init_gate.load(std::memory_order_acquire);
		if (address == 0x2739f4 && (spectator_init || rematch_init) && static_cast<u32>(ppu.lr) == 0x5b240)
		{
			// Holds only the last weak-handle readiness test before the scene-2 request; the guest callback that sets
			// resource state 7 keeps running.
			const u32 id = static_cast<u32>(ppu.gpr[4]);
			static constexpr code_digest::site<9> continuation{{0x2739f4, 0x273a30, 0x273abc, 0x2734c0, 0x2734c4, 0x2734d0, 0x5b23c,
				0x5b244, 0x5b248}, code_digest::parse("89b5400e67397c21462e8fdbcb92badf4cd0548aa8a5f52f8b1f284369b61a63")};
			const bool pinned = can_skip && id <= 0xc6 && vm::check_addr(0x2739f4, vm::page_readable, 0xcc) &&
			                    vm::check_addr(0x2734c0, vm::page_readable, 20) && vm::check_addr(0x5b234, vm::page_readable, 0x18) &&
			                    pbd::guest_code::matches(continuation) &&
			                    vm::check_addr(pbd::supported_game::scene_address, vm::page_readable, 8) &&
			                    +vm::read32(pbd::supported_game::scene_address) == 1 && +vm::read32(pbd::supported_game::subscene_address) == 44 &&
			                    vm::check_addr(pbd::supported_game::game_mode_address, vm::page_readable, 4) &&
			                    +vm::read32(pbd::supported_game::game_mode_address) == 4;
			if (!pinned)
			{
				pbd_fn_log.error("VS init gate: continuation readiness call or VS scene changed");
				ppu.state += cpu_flag::exit;
				return hook_action::fatal;
			}
			if (stall_rematch(ppu, rematch_init, replay))
				return hook_action::fatal;
			if (spectator_init == 1 || rematch_init)
			{
				// An absent/stale weak handle follows the ordinary predicate, including its cleanup.
				if (!vm::check_addr(0x46e63c, vm::page_readable, 4))
				{
					ppu.state += cpu_flag::exit;
					return hook_action::fatal;
				}
				const u32 table = +vm::read32(0x46e63c);
				if (!table || table > 0xfffffff8u - 8u * id || !vm::check_addr(table + 8u * id, vm::page_readable, 8))
				{
					ppu.state += cpu_flag::exit;
					return hook_action::fatal;
				}
				const u32 node = +vm::read32(table + 8u * id);
				const bool valid_handle = node && vm::check_addr(node, vm::page_readable, 0x4c) &&
				                          +vm::read32(node + 0xc) == +vm::read32(table + 8u * id + 4);
				const auto gate = pbd::rematch::gate_resource(rematch_init, spectator_init == 1, valid_handle,
					valid_handle && +vm::read32(node + 0x48) == 7u, gate_hold.load(std::memory_order_acquire));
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
		}
		return {};
	}

	void probe_capture::record(ppu_thread& ppu, u32 address, bool replay, bool skip, u32 task)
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
				row.reg0 = task ? task : (m_reg0 >= 0 ? (m_reg0 == 32 ? ppu.lr : ppu.gpr[m_reg0]) : 0);
				row.reg1 = m_reg1 >= 0 ? (m_reg1 == 32 ? ppu.lr : ppu.gpr[m_reg1]) : 0;
				row.cyc = pbd::owner_timeline::enabled ? pbd::owner_timeline::thread_cycles() : 0;
			}
			else
			{
				m_overflow = true;
			}
		}
	}

	hook_action hook_event::run()
	{
		if (const auto action = admit())
			return *action;
		trace_render();
		if (const auto action = detail::voice_actions(ppu, address))
			return *action;
		if (const auto action = owner_entry())
			return *action;
		if (pbd::throw_break::is_input_hook(address) && g_fxo->is_init<pbd::rollback_session>())
			g_fxo->get<pbd::rollback_session>().throw_break_probe(ppu, address);
		if (address == pbd::supported_game::gpu_load_probe && g_fxo->is_init<pbd::rollback_session>())
			ppu.gpr[3] = g_fxo->get<pbd::rollback_session>().gpu_elapsed_time(ppu, ppu.gpr[3]);
		player_draw_gate();
		effects_draw_gate();
		camera_gate();
		fight_gate();
		skip_unless();
		can_skip = c.configured().sites().has_skip_path(address);
		if (const auto action = character_policy())
			return *action;
		if (const auto action = vs_gate())
			return *action;
		task_dispatch();
		skip_guard();
		random_event random{random_runtime(), ppu, address, replay, skip, task, task_slot};
		random.inspect_mt();
		random.inspect_keyed_replay();
		random.draw_diagnostics();
		random.random_audit();
		wait_resources();
		session_exit_gate();
		random.seed_mobs();
		random.seed_stage();
		clear_exit_gate();
		random.reseed_match();
		early_flush();
		random.random_fence();
		random.restore_random();
		c.probe.record(ppu, address, replay, skip, task);
		return skip ? hook_action::skip : hook_action::continue_guest;
	}

#ifdef PBD_DIAGNOSTIC_BUILD
	// Stage steering reads the select screen's work and player records from its live input call.
	void note_select_screen(ppu_thread& ppu, u32 address, bool replay) noexcept
	{
		auto& t = cfg().test;
		if (t.steer_stage && !replay && address == 0xb0cf0 && static_cast<u32>(ppu.lr) == 0x5b3ec)
		{
			t.select_work = static_cast<u32>(ppu.gpr[3]);
			t.select_players = static_cast<u32>(ppu.gpr[4]);
		}
	}

	bool stall_rematch(ppu_thread& ppu, bool rematch_init, bool replay)
	{
		if (!cfg().test.rematch_freeze.take(rematch_init, !replay && !pbd::practice::native::in_native_call()))
			return false;
		// Outside the session callback, so the freeze probe does not take the sleep for a peer hold. Releasing passive VM
		// ownership stalls only this PPU; other threads and the record writer go on.
		pbd_fn_log.warning("Freeze probe test: Rematch main PPU stall begin pc 0x%x lr 0x%llx duration_ms %u",
			ppu.cia, ppu.lr, pbd::freeze_probe::rematch_stall::milliseconds);
		vm::temporary_unlock(ppu);
		const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(pbd::freeze_probe::rematch_stall::milliseconds);
		while (std::chrono::steady_clock::now() < until && !Emu.IsStopped() && !(ppu.state & cpu_flag::exit))
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		pbd_fn_log.warning("Freeze probe test: Rematch main PPU stall end");
		return ppu.test_stopped();
	}
#endif
} // namespace pbd::fn_hook::detail
