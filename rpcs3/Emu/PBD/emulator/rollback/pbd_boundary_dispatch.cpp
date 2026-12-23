#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/rollback/pbd_checkpoint_compatibility.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

bool pbd::session_runtime::boundary::check_checkpoint_compatibility()
{
	// The key comes from the launcher at start, or from a match return before its reboot; guest
	// callbacks cannot change it. It is read once per boot: bit 0 holds the answer, the rest the boot it was read for.
	static std::atomic<u64> checked{~u64{0}};
	constexpr u64 boot_bits = ~u64{0} >> 1;
	const u64 boot = static_cast<u64>(Emu.GetEmulationIdentifier()) & boot_bits;
	u64 known = checked.load(std::memory_order_acquire);
	if (known >> 1 != boot)
	{
		known = (boot << 1) | static_cast<u64>(pbd::checkpoint_compatibility::accepts(engine.configuration.find("PBD_CHECKPOINT_COMPATIBILITY_KEY")));
		checked.store(known, std::memory_order_release);
	}
	if (!(known & 1))
	{
		pbd_session_log.error("Checkpoint compatibility changed; run setup again.");
		finish(guard_failed);
		engine.end_callback();
		return true;
	}

	return false;
}

bool pbd::session_runtime::boundary::prepare_live_boundary()
{
	if (diagnostic_hooks::saved_fighter_probe(*this))
		return true;
	if (engine.session.enabled && pc == pcs[0] && !engine.update_active && !engine.reexecution.active && !engine.direct_match.owns_game() &&
		!pbd::character_rule::normalize(ppu, engine.generation))
	{
		match.peer.fault = "character_rule_unverified";
		finish(guard_failed);
		engine.in_callback.store(false);
		return true;
	}
	if (engine.session.enabled && pc == pcs[0] && !engine.update_active && !engine.reexecution.active && !engine.session.start_synced &&
		engine.direct_match.enabled())
	{
		// The file supplies the match context. Keep menu alignment and its seed sync out of direct entry.
		// Start resources only after the ordinary entry checks have observed the clean startup below.
		engine.session.start_synced = true;
	}

	return false;
}

bool pbd::session_runtime::boundary::open_boundary_presentation()
{
	if (pc == pcs[0] && !engine.update_active && !engine.reexecution.active &&
		(!engine.direct_match.enabled() || engine.direct_match.begun()))
	{
		pbd::held_presentation::output().play(engine.next_index);
		pbd::output_gain::output().open(pbd::output_gain::fade_in_ms);
		if (!pbd::replay_standby::playback_publish_presentation())
		{
			finish(guard_failed);
			engine.end_callback();
			return true;
		}
	}
	return false;
}

void pbd::session_runtime::boundary::start_match_recording()
{
	if (playback.match_replay.requested && pc == pcs[0] && !engine.update_active && !engine.reexecution.active && !playback.match_replay.attempted)
	{
		playback.match_replay.attempted = true;
		std::array<be_t<u32>, 2> scene{};
		be_t<u8> rounds{};
		u32 counter = 0;
		const bool clean_scene = vm::try_access(pbd::supported_game::scene_address, scene.data(), sizeof(scene), false) &&
		                         scene[0] == 3u && scene[1] == 44u;
		static constexpr pbd::code_digest::site<6> phase_words{{0x413a4, 0x413a8, 0x413e4, 0x443c4, 0x44790, 0x448d8},
			pbd::code_digest::parse("8c9e9b43bf41ee8ae5815f25f8a6d99402f504a00fefb70a4a818938dba21519")};
		const bool phase_code = pbd::guest_code::matches(phase_words);
		if (playback.match_replay.setup_error)
			replay_refuse(engine.next_index, playback.match_replay.setup_error);
		else if (!match.peer.file || engine.next_index != engine.start_index || engine.session.matches || practice.rewind || playback.replay.taken ||
				 !clean_scene || Emu.GetTitleID() != pbd::supported_game::title_id || !phase_code)
			replay_refuse(engine.next_index, "fresh_character_select_required");
		else if (!replay_clean_checkpoint(playback.match_replay.clean_state, playback.match_replay.state_sha256))
			replay_refuse(engine.next_index, "checkpoint_identity_mismatch");
		else if (!read_word(pbd::supported_game::frame_counter, counter) || counter != (0x80000000u | (engine.session.seed & 0x00ffffffu)) ||
				 !engine.session.generator_syncs || !engine.session.random_panel_syncs ||
				 !vm::try_access(game_address::rounds_option, &rounds, sizeof(rounds), false) || u8{rounds} < 1 || u8{rounds} > 5)
			replay_refuse(engine.next_index, "clean_seed_or_rules_unverified");
		else
		{
			playback.match_replay.next = engine.next_index;
			replay_events(playback.match_replay.lifecycle.begin(1, engine.next_index, counter, u8{rounds}, true));
		}
	}
}

bool pbd::session_runtime::boundary::reclaim_session_history(u32 index)
{
	if (engine.history.session_history_rolling && pc == pcs[0] && !engine.update_active && !engine.reexecution.active)
	{
		const auto deadline = session_clock::now() + std::chrono::milliseconds(500);
		bool unlocked = false;
		while (!pbd::session_history::buffer<u8, max_updates>::reclaimable(index + 64, history_retired(engine, match.peer)))
		{
			if (!unlocked)
			{
				vm::temporary_unlock(ppu);
				unlocked = true;
			}
			if (pbd_emulation_stopping(ppu) || session_clock::now() >= deadline)
			{
				pbd_session_log.error("Session history could not retire boundary %u before reuse.", index);
				finish(output_failed);
				engine.in_callback.store(false);
				return true;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
	return false;
}

bool pbd::session_runtime::boundary::claim_practice_history(u32 index)
{
	if (engine.history.practice_continuous)
	{
		const auto refuse_history = [&](const char* reason)
		{
			pbd_session_log.error("Practice history refused at boundary %u: %s", index, reason);
			finish(guard_failed);
			engine.in_callback.store(false);
		};
		if (index >= 0x7fff0000u - std::min(initial_state().input_counter, 0x7fff0000u))
		{
			refuse_history("counter_safety_ceiling");
			return true;
		}
		if (!engine.history_contains(index))
		{
			if (pc != pcs[0] || engine.update_active || engine.reexecution.active)
			{
				refuse_history("stale_or_unclaimed_boundary");
				return true;
			}
			const auto deadline = session_clock::now() + std::chrono::milliseconds(500);
			bool unlocked = false;
			while (!engine.history.practice_window.reclaimable(index, engine.written_through.load(std::memory_order_acquire)))
			{
				if (!unlocked)
				{
					vm::temporary_unlock(ppu);
					unlocked = true;
				}
				if (pbd_emulation_stopping(ppu) || session_clock::now() >= deadline)
				{
					refuse_history("writer_retirement_timeout");
					return true;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			engine.sample_at(index) = {};
			engine.tick_at(index) = {};
			engine.match_at(index) = 0;
			engine.neutral_at(index) = 0;
			engine.start_executed_at(index) = 0;
			if (!engine.history.practice_window.claim(index, engine.written_through.load(std::memory_order_acquire)))
			{
				refuse_history("writer_retirement_changed");
				return true;
			}
		}
	}
	return false;
}

bool pbd::session_runtime::boundary::restore_direct_round(u32 index)
{
	if (pc == pcs[0] && !engine.update_active && !engine.reexecution.active && engine.direct_match.enabled())
	{
		bool reconstructed = false;
		if (!engine.direct_match.round_boundary(ppu, index, &reconstructed))
		{
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
		if (reconstructed)
		{
			// The round's first tick takes nothing from the rows before: the recording keeps a round start only where the throw
			// break rule tracked no press (pbd_live_replay).
			engine.throw_break.restart = index;
			playback.replay.round_reconstructed = true;
			engine.last_fight_index = ~0u;
			playback.replay.was_fighting = false;
			// The stock initializer owns guest held state. Re-anchor only the host check of the next rising edge.
			std::array<u32, 2> native_held{};
			if (!read_word(game_address::held_masks, native_held[0]) || !read_word(game_address::held_masks + 4, native_held[1]))
			{
				pbd_session_log.error("Round reconstruction refused: native_round_held_readback at boundary %u", index);
				finish(guard_failed);
				engine.in_callback.store(false);
				return true;
			}
			engine.previous_held = native_held;
		}
	}
	return false;
}

void pbd::session_runtime::boundary::finish_fast_playback(u32 index)
{
	// Watching from a moment: the fast forward ends at that frame of that match.
	if (playback.replay.fast.active && playback.replay.fast.to_match && !engine.update_active && !engine.reexecution.active && pc == pcs[0] &&
		pbd::replay_viewer::seek_finished(playback.replay.fast.to_match, playback.replay.fast.to_frame, engine.session.matches, engine.session.in_match, pbd::session_runtime::match_frame(engine, index)))
		end_replay_fast(engine, playback, index);
	if (playback.replay.fast.active && !engine.update_active && !engine.reexecution.active && pc == pcs[0] &&
		pbd::replay_viewer::round_forward_finished(playback.takeover.next_match, playback.takeover.next_round,
			engine.session.matches, engine.session.in_match, playback.replay.round, playback.replay.was_fighting))
		end_replay_fast(engine, playback, index);
}

bool pbd::session_runtime::boundary::run_practice_controls(u32 index)
{
	if (practice.rewind && !engine.update_active && !engine.reexecution.active && pc == pcs[0])
	{
		const auto result = practice_controls_at(index);
		if (result == replay_control_result::restored)
		{
			playback.takeover.redispatch = false;
			engine.end_callback();
			return true;
		}
		if (result == replay_control_result::stopped)
		{
			finish(emulation_stopped);
			engine.end_callback();
			return true;
		}
		// After the controls, so a restart or placement made at this boundary is what the sample sees.
		practice_steps{*this}.practice_read_sides();
		practice_steps{*this}.practice_sides_follow(index);
		practice_steps{*this}.practice_read_moves(index);
		practice_steps{*this}.practice_watch_contact(index);
		practice_steps{*this}.practice_offense_begin(index);
	}
	return false;
}

void pbd::session_runtime::boundary::dispatch_tick(u32 index, update_sample& row, session_clock::time_point start)
{
	pbd::stall_metrics::scope measure_dispatch("tick_dispatch", pc, engine.stage, true, 200'000);
	row.stage = engine.stage;
	row.last_pc = pc;
	tick_dispatch dispatch{*this, index, row};
	// This exit is outside handle(), so it stamps and clears in_callback itself; otherwise the writer's end rows never
	// write and the stop blocks in the join. The stamp comes first for the freeze probe.
	if (pc == pcs[0] && !pbd::fn_hook::voice_boundary_ok())
	{
		dispatch.fail("voice_lease_imbalance");
		engine.end_callback();
		return;
	}

	// Round-transition mode (ordinary runs only): one-round contract guards are recorded and injection continues, so
	// round ends and starts are observed. Corrections and peers keep them fatal.
	const bool soft_mode = engine.round_transitions && !engine.correction.active && !match.peer.enabled;
	dispatch.handle(soft_mode);
	dispatch.commit_spectator();
	const auto end = session_clock::now();
	row.host_end_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(end - engine.origin).count();
	row.hook_duration_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
	measure_dispatch.finish();
	if (row.completed && match.peer.enabled && !engine.session.region_ring.empty())
	{
		auto& slot = engine.session.region_ring[index % 128];
		if (slot.tag == index + 1 && row.host_end_ns >= row.host_start_ns)
			slot.witness.update_ns = row.host_end_ns - row.host_start_ns;
	}
	complete_row(index, row);
	engine.end_callback();
}

void pbd::session_runtime::tick_dispatch::commit_spectator()
{
	if (spectator.channel && row.completed && !engine.reexecution.active && (!engine.direct_match.live_inputs() || spectator.frame))
	{
		const u32 played = spectator.channel->consumed();
		const bool committed = spectator.channel->commit(ppu.id, pc, index, row, spectator.expected);
		if (!committed)
			fail("spectator_completed_row_unverified");
		if (committed && spectator.execution_file)
		{
			const auto& tick = engine.tick_at(index);
			const u32 source_index = spectator.channel->recorded_boundary(index);
			const auto encoded = pbd::lobby_set::sync_record({source_index, tick.session_segment, tick.frame_counter, tick.scene[0], hash_mask(index), tick.gate_hold,
				tick.combat, tick.read && tick.combat_read && tick.generator_read});
			const std::vector<u8> facts(encoded.begin(), encoded.end());
			const auto text = fmt::format("{\"type\":\"spectator_frame\",\"gameNumber\":%u,\"frame\":%u,\"boundary\":%u,\"leftPadWord\":%u,\"rightPadWord\":%u,\"leftInjectedWord\":%u,\"rightInjectedWord\":%u,\"syncFacts\":{\"encoding\":\"pbd-sync-facts-v1\",\"definition\":\"pbd-peer-sync-v3\",\"data\":\"%s\",\"digest\":\"%s\"}}\n",
				spectator.channel->game(), played, source_index, row.raw[0], row.raw[1], row.ports[0].injected_r3, row.ports[1].injected_r3,
				pbd::lobby_set::base64url(facts), hash_hex(facts.data(), facts.size()));
			if (spectator.execution_file.write_checked(text.data(), text.size()) != text.size())
				fail("spectator_execution_trace_failed");
		}
		spectator.frame.reset();
	}
}
