// The selected PPU executes boundary stages in order; callbacks publish rows only after their guest work completes.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/core/practice/pbd_practice_match_prompt.h"
#include "Emu/PBD/emulator/customs/pbd_fight_money_native.h"

#include "Emu/PBD/emulator/display/pbd_overlay_controls.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// keep_peer runs on every pass of the hold below and returns false once the session has ended; the call site supplies it
// with the peer transport.
replay_control_result pbd::session_runtime::boundary::game_overlay_controls_at(u32 index, const auto& keep_peer)
{
	return overlay_controls<std::remove_cvref_t<decltype(keep_peer)>>{*this, index, keep_peer}.run();
}

// Opens the full stage list for both players once per emulation at the first owner boundary, before any snapshot or
// digest. False ends the session.
bool pbd::session_runtime::boundary::open_original_stages()
{
	if (pc != pcs[0] || engine.update_active || engine.reexecution.active || pbd::stage_rule::applied(engine.generation))
		return true;
	if (pbd::stage_rule::apply(ppu, engine.generation))
		return true;
	pbd_session_log.error("The original stages could not be made available: the game's save is not the one expected.");
	finish(guard_failed);
	engine.end_callback();
	return false;
}

// Applies the launcher's sound options once per emulation before any snapshot; the digest leaves them out. Only an
// owner thread that could not be restored ends the session.
bool pbd::session_runtime::boundary::apply_sound_options()
{
	if (!engine.sound_options.pending() || pc != pcs[0] || engine.update_active || engine.reexecution.active)
		return true;
	const auto result = engine.sound_options.apply_at_owner_boundary(ppu, pc,
		engine.next_index == 0 && engine.start_index == 0 && !engine.session.start_synced);
	if (result.status == pbd::sound_options::application_status::waiting)
		return true;
	const bool applied = result.status == pbd::sound_options::application_status::applied;
	const auto word_json = [&](u32 address)
	{
		u32 value = 0;
		return read_word(address, value) ? fmt::format("%u", value) : std::string("null");
	};
	const auto scene = word_json(pbd::supported_game::scene_address), subscene = word_json(pbd::supported_game::subscene_address);
	const auto text = fmt::format("{\"type\":\"sound_options\",\"applied\":%s,\"reason\":\"%s\",\"context_preserved\":%s,"
								  "\"setters\":%u,\"scene\":%s,\"subscene\":%s}\n",
		json_bool(applied), result.reason, json_bool(result.context_preserved), result.setters_completed, scene, subscene);
	if (match.peer.file)
		match.peer.file.write(text.data(), text.size());
	else
		pbd_session_log.notice("Sound option result: %s", text);
	if (applied)
	{
		pbd_session_log.notice("Sound settings applied.");
		return true;
	}
	if (pbd::sound_options::play_continues(result))
	{
		pbd_session_log.warning("Sound settings were not applied (%s, scene %s/%s); the game keeps its own.", result.reason, scene,
			subscene);
		return true;
	}
	pbd_session_log.error("Sound settings left the game's main thread in an unknown state (%s).", result.reason);
	finish(guard_failed);
	engine.end_callback();
	return false;
}

// The launcher's STOP becomes this session's at its first live boundary, so the player's End is answered in every mode.
void pbd::session_runtime::boundary::take_stop_request()
{
	engine.stop_handed_over = true;
	if (const auto stop = pbd::stop_request::session_path(); !stop.empty() && engine.stop_file.empty())
	{
		const auto text = stop.u8string();
		engine.stop_file.assign(text.begin(), text.end());
	}
}

#include "Emu/PBD/core/rollback/pbd_checkpoint_compatibility.h"

void pbd::session_runtime::boundary::run()
{
	// A new frame: no battle update runs for the last tick any more, whatever this boundary does next.
	if (pc == pcs[0])
		engine.throw_break.executing.reset();
	if (check_checkpoint_compatibility())
		return;
	// The session can reach this boundary before the general function probe. Grant before start agreement or snapshots;
	// the shared per-generation guard also covers the probe used by setup, offline play and Customize.
	if (!pbd::fight_money::boundary(ppu, pc))
	{
		finish(guard_failed);
		engine.end_callback();
		return;
	}
	if (wait_for_replay_boot() || !open_original_stages() || !apply_sound_options() || local_standby() || match_standby() ||
		spectator_standby())
		return;
	// Play begins past every standby. STOP is the session's from here, answered only where its readers always answered it; a held
	// boundary or a peer session's configuration took it earlier, where its own reader starts.
	if (!engine.stop_handed_over && !match.lobby.match_standby && !spectator.standby)
		take_stop_request();
	// Session alignment barrier (see session_state::segments_state::number): at the first callback of a LIVE dispatch, a scene change outside a match
	// (or into / out of one) starts a new segment; peers align its first boundary to the same index before anything of the tick is set.
	if (prepare_live_boundary())
		return;
	if (session_start_sync() || spectator_boundary())
		return;
	// Play begins and the output fades in at the first live boundary past the start sync; a replay's sound waits for
	// its recorded game to begin.
	if (open_boundary_presentation())
		return;
	start_match_recording();
	if (lobby_set_start())
		return;
	if (session_segment_barrier())
		return;
	// The verification re-execution of tick N runs as a repeat row and is never published.
	const u32 index = engine.reexecution.active ? engine.reexecution.index : engine.next_index;
	if (reclaim_session_history(index))
		return;
	if (claim_practice_history(index))
		return;
	// Exit gate, decided at the boundary of the tick whose screen handler runs next.
	if (pc == pcs[0] && !engine.update_active && !engine.reexecution.active)
		pbd::fn_hook::rematch_vs_init_gate.store(engine.session.enabled && engine.session.gate.enabled && match.peer.enabled &&
													 match.lobby.rematch.straight_to_vs() && engine.session.segments.scene == 1u,
			std::memory_order_release);
	if (exit_gate(index))
		return;
	// Publish the boundary so generic function probes can attribute their events to a tick and a pass.
	if (pbd::fn_hook::requested())
		pbd::fn_hook::note_boundary(index, engine.reexecution.active);
	if (!engine.history.practice_continuous && index >= engine.extent())
	{
		finish(update_limit);
		engine.end_callback();
		return;
	}
	// Reconstruct after publishing this boundary, before choosing its first input. Physical ticks remain monotone.
	if (restore_direct_round(index))
		return;
	finish_fast_playback(index);
	// The shared panel is the sole controller owner while visible and the only reader of the lobby set channel, polled
	// on every fresh boundary.
	if (hold_game_overlay(index))
		return;
	if (apply_replay_controls(index))
		return;
	if (run_practice_controls(index))
		return;
	const auto start = session_clock::now();
	// Correction repeats overwrite the unpublished provisional row in place; a diagnostic repeat uses its own row.
	update_sample* const repeat = diagnostic_hooks::repeat_sample(engine);
	auto& row = repeat ? *repeat : engine.sample_at(index);
	if (choose_inputs(index, row, start))
		return;
	dispatch_tick(index, row, start);
}

namespace
{
	// What the player reads when the session start refuses with `guard`; nullptr for a guard that is not a start refusal.
	const char* start_refusal(std::string_view guard)
	{
		if (guard == "session_options_mismatch")
			return pbd::lobby_set::start_policy_refusal;
		if (guard == "session_setup_mismatch")
			return pbd::setup_digest::setup_refusal;
		if (guard == pbd::setup_digest::setup_unreadable_guard)
			return pbd::setup_digest::setup_unreadable_refusal;
		return nullptr;
	}
} // namespace

bool pbd::session_runtime::boundary::session_start_sync()
{
	if (engine.session.enabled && pc == pcs[0] && !engine.update_active && !engine.reexecution.active && !engine.session.start_synced)
	{
		// The first frame gets the same menu sync as every later segment, so the first stage roulette stops alike on
		// both peers.
		engine.session.start_synced = true;
		if (engine.session.seed_set)
		{
			be_t<u32> counter_word = 0x80000000u | (engine.session.seed & 0x00ffffffu);
			const u32 r13 = static_cast<u32>(ppu.gpr[13]);
			be_t<u32> seed_word = engine.session.seed;
			u8 flag = 0;
			const bool ok = vm::try_access(pbd::supported_game::frame_counter, &counter_word, sizeof(counter_word), true) &&
			                vm::try_access(r13 - pbd::supported_game::random_tls::seed_before_r13, &seed_word, sizeof(seed_word), true) && vm::try_access(r13 + pbd::supported_game::random_tls::flag_after_r13, &flag, 1, true);
			pbd_session_log.warning("Session: start sync at boundary %u: frame counter %u, generator reseeded from %u (%s)", engine.next_index,
				u32{counter_word}, engine.session.seed, ok ? "ok" : "FAILED");
			if (ok)
				engine.session.generator_syncs++;
			// The random-panel characters the checkpoint carries are replaced by seed-derived ones on both peers (segment 0).
			if (!sync_random_panel(0))
			{
				match.peer.fault = "character_rule_panel_sync";
				finish(guard_failed);
				engine.in_callback.store(false);
				return true;
			}
			take_segment_digest(0);
		}
		// Names and ranks from the first frame on; with a peer PLAYER DATA waits for the first barrier where both PCs
		// announce the same.
		{
			u32 scene = 0;
			read_word(pbd::supported_game::scene_address, scene);
			profile_steps{engine, match, spectator}.write_game_profiles(engine.next_index, scene);
		}
		if (engine.session.digests.enabled && match.peer.enabled)
		{
			// Options digest at the session start + button-map exchange (see session_state::digests_state::enabled). This is a barrier: nothing of the
			// session runs until both peers have each other's map and start digest.
			std::string listing;
			u32 other_slot = 0;
			record_start_digest(listing, other_slot);
			const u32 announce = engine.next_index > 0 ? engine.next_index - 1 : 0;
			if (wait_start_digest(announce))
				return true;
			peer_send(announce); // the other peer may still be waiting for this one's map
			if (!match.peer.fault && engine.session.digests.peer_options[0x10000 % 8] != engine.session.digests.options)
				match.peer.fault = "session_options_mismatch";
			if (!match.peer.fault)
			{
				engine.session.digests.maps_installed = vm::try_access(other_slot, engine.session.digests.peer_map.data(), 32, true);
				std::string map_hex;
				for (u8 b : engine.session.digests.peer_map)
					fmt::append(map_hex, "%02x", b);
				pbd_session_log.warning("Session: start digests equal; the other side's button map installed at 0x%x (%s): %s", other_slot, engine.session.digests.maps_installed ? "ok" : "FAILED", map_hex);
			}
			if (match.peer.fault)
			{
				if (const char* refusal = start_refusal(match.peer.fault))
				{
					pbd_session_log.error("%s", refusal);
					if (match.lobby.set)
						match.lobby.set->refuse(match.peer.fault, refusal);
				}
				pbd_session_log.error("Guard '%s' failed at the session start (local options %08x: %s; the other peer logs its own).", match.peer.fault, engine.session.digests.options, listing);
				finish(guard_failed);
				engine.end_callback();
				return true;
			}
		}
	}
	return false;
}

bool pbd::session_runtime::boundary::hold_game_overlay(u32 index)
{
	if (engine.game_overlay.enabled && !engine.update_active && !engine.reexecution.active && pc == pcs[0])
	{
		// Resend the previous boundary while held, so lost owned input can still confirm the end and the peer stays alive.
		const u32 announce = index > 0 ? index - 1 : 0;
		auto last_send = session_clock::time_point{};
		const auto keep_peer = [&]() -> bool
		{
			if (!match.peer.enabled)
				return true;
			if (session_clock::now() - last_send > std::chrono::milliseconds(10))
			{
				peer_send(announce);
				last_send = session_clock::now();
			}
			peer_poll(announce);
			if (!match.peer.fault)
				return true;
			pbd_session_log.error("Guard '%s' failed while the in-game menu held boundary %u.", match.peer.fault, index);
			finish(guard_failed);
			return false;
		};
		const auto result = game_overlay_controls_at(index, keep_peer);
		engine.overlay_poll_ns.store(0);
		if (result == replay_control_result::stopped)
		{
			finish(emulation_stopped);
			engine.end_callback();
			return true;
		}
	}
	return false;
}

void pbd::session_runtime::boundary::record_start_digest(std::string& listing, u32& other_slot)
{
	const auto digest_ranges = [&](std::initializer_list<std::pair<u32, u32>> ranges, std::string& listing) -> u32
	{
		u32 digest = 0x811c9dc5u;
		for (const auto& [address, size] : ranges)
		{
			std::array<u8, 64> bytes{};
			const bool ok = size <= bytes.size() && vm::try_access(address, bytes.data(), size, false);
			fmt::append(listing, "%s0x%x:", listing.empty() ? "" : " ", address);
			for (u32 i = 0; i < size; i++)
			{
				const u8 b = ok ? bytes[i] : 0xee;
				digest = (digest ^ b) * 0x01000193u;
				fmt::append(listing, "%02x", b);
			}
		}
		return digest;
	};
	engine.session.digests.options = digest_ranges({{pbd::supported_game::game_mode_address, 4}, {game_address::round_options, 13}, {game_address::rounds_option, 1}, {pbd::replay_memory::left_wins, 8}, {game_address::game_rules, 8}, {game_address::game_rules + 0x10, 12},
													   {game_address::pause_flag, 4}, {game_address::save_preferences, 6}, {game_address::save_last_characters[0], 8}, {game_address::select_record(0), 4}, {game_address::select_record(1), 4}, {game_address::select_record(0) + game_address::select_handicap, 2}, {game_address::select_record(1) + game_address::select_handicap, 2}},
		listing);
	engine.session.digests.options = pbd::lobby_set::start_policy_digest(engine.session.digests.options, pbd::fn_hook::keyed_draws_enabled(),
		pbd::character_rule::banned(engine.generation));
	engine.session.digests.options_seq = 0x10000;
	const u32 own_slot = game_address::controller_mappings + 32 * (match.peer.role ? 1u : 0u);
	other_slot = game_address::controller_mappings + 32 * (match.peer.role ? 0u : 1u);
	engine.session.digests.own_map_valid = vm::try_access(own_slot, engine.session.digests.own_map.data(), 32, false);
	pbd_session_log.warning("Session: options digest %08x at the start (%s)", engine.session.digests.options, listing);
}

// Hold the first boundary until both start digests arrive, polling Leave and the lobby without advancing the guest.
bool pbd::session_runtime::boundary::wait_start_digest(u32 announce)
{
	const auto from = session_clock::now();
	const auto pause_credit = peer_pause_credit();
	auto last_send = from;
	auto stop_read = from;
	bool held = false;
	session_wait_modal waiting{session_wait_leave()};
	peer_send(announce);
	while (!match.peer.fault)
	{
		peer_poll(announce);
		if (match.peer.fault)
			break;
		if (engine.session.digests.peer_map_valid && engine.session.digests.peer_options_seq[0x10000 % 8] == 0x10000)
			break;
		if (pbd_emulation_stopping(ppu))
		{
			waiting.end();
			pbd_session_log.warning("Emulation stopped during the session start wait.");
			finish(emulation_stopped);
			engine.end_callback();
			return true;
		}
		if (!std::exchange(held, true))
			vm::temporary_unlock(ppu);
		if (waiting.poll())
		{
			waiting.end();
			leave_session_wait(announce);
			engine.end_callback();
			return true;
		}
		if (lobby_wait_end())
		{
			waiting.end();
			engine.end_callback();
			return true;
		}
		if (stop_file_written(stop_read))
		{
			waiting.end();
			pbd_session_log.warning("Stop seen during the session start wait: session ended by the player.");
			finish(user_stopped);
			engine.end_callback();
			return true;
		}
		if (session_clock::now() - last_send > std::chrono::milliseconds(10))
		{
			peer_send(announce);
			last_send = session_clock::now();
		}
		if (peer_wait_expired(from, 180, pause_credit))
		{
			if (!match.peer.fault)
				match.peer.fault = "session_start_timeout";
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	waiting.end();
	return false;
}
