// The selected PPU executes boundary stages in order; callbacks publish rows only after their guest work completes.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/session/pbd_segment_agreement.h"
#include "Emu/PBD/emulator/match/pbd_spectator_session.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/core/practice/pbd_practice_match_prompt.h"
#include "Emu/PBD/emulator/customs/pbd_fight_money_native.h"

#include "Emu/PBD/emulator/display/pbd_overlay_controls.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/Cell/lv2/sys_mutex.h"
#include "Emu/IdManager.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/match/pbd_stage_rule_native.h"

using namespace pbd::session_runtime;

// Opens the full stage list for both players once per emulation at the first owner boundary, before any snapshot or
// digest. A failure ends the session.
bool pbd::session_runtime::boundary::open_original_stages()
{
	if (!fresh_boundary() || pbd::stage_rule::applied(engine.generation))
		return false;
	const auto* reason = pbd::stage_rule::apply(ppu, engine.generation);
	if (!reason)
		return false;
	pbd_session_log.error("The original stages could not be made available (%s).", reason);
	end_at_guard("original_stages_unavailable", guard_record::detail);
	return true;
}

// Applies the launcher's sound options once per emulation before any snapshot; the digest leaves them out. Only an
// owner thread that could not be restored ends the session.
bool pbd::session_runtime::boundary::apply_sound_options()
{
	if (!engine.sound_options.pending() || !fresh_boundary())
		return false;
	return finish_sound_options(engine.sound_options.apply_at_owner_boundary(ppu, pc, engine.next_index == 0 && !engine.session.start_synced));
}

bool pbd::session_runtime::boundary::finish_sound_options(const pbd::sound_options::application_result& result)
{
	if (result.status == pbd::sound_options::application_status::waiting)
		return false;
	const bool applied = result.status == pbd::sound_options::application_status::applied;
	const auto word = [&](u32 address)
	{
		u32 value = 0;
		return read_word(address, value) ? std::optional<u32>(value) : std::nullopt;
	};
	const auto scene = word(pbd::supported_game::scene_address), subscene = word(pbd::supported_game::subscene_address);
	pbd::try_optional([&]
		{
			const auto text = pbd::json::object_writer{}
		                          .string("type", "sound_options")
		                          .boolean("applied", applied)
		                          .string("reason", result.reason)
		                          .boolean("context_preserved", result.context_preserved)
		                          .integer("setters", result.setters_completed)
		                          .integer("scene", scene)
		                          .integer("subscene", subscene)
		                          .line();
			if (match.peer.file)
				match.peer.file.write(text.data(), text.size());
			else
				pbd_session_log.notice("Sound option result: %s", text);
		});
	if (applied)
	{
		pbd_session_log.notice("Sound settings applied.");
		return false;
	}
	if (pbd::sound_options::play_continues(result))
	{
		pbd_session_log.warning("%s (%s, scene %s/%s).", pbd::sound_options::refusal_summary(result), result.reason,
			scene ? std::to_string(*scene) : "null", subscene ? std::to_string(*subscene) : "null");
		return false;
	}
	pbd_session_log.error("Sound settings left the game's main thread in an unknown state (%s).", result.reason);
	end_at_guard("guest_call_thread_not_restored", guard_record::detail);
	return true;
}

// The launcher's STOP becomes this session's at its first live boundary, so the player's End is answered in every mode.
void pbd::session_runtime::boundary::take_stop_request()
{
	engine.stop_handed_over = true;
	if (auto stop = pbd::stop_request::session_path(); !stop.empty() && !engine.stop_file.named())
		engine.stop_file.name(std::move(stop));
}

// The writer can finish as soon as the callback is left. Even a refused tick needs its final timing first.
// Some exits before dispatch have released the callback already (release_callback).
void pbd::session_runtime::boundary::run()
{
	run_steps();
	if (engine.callback.inside())
		engine.end_callback();
}

void pbd::session_runtime::boundary::run_steps()
{
	// A new frame: no battle update runs for the last tick any more, whatever this boundary does next.
	if (pc == boundary_pc)
		engine.throw_break.executing.reset();
	if (check_checkpoint_compatibility())
		return;
	// The session can reach this boundary before the general function probe. Check the words before start agreement or snapshots;
	// the shared per-generation guard also covers the probe used by setup, offline play and Customize.
	pbd::fight_money::boundary(ppu, pc);
	if (wait_for_replay_boot() || open_original_stages() || apply_sound_options() || local_standby() || match_standby() ||
		(fresh_boundary() && watcher().hold_standby()))
		return;
	// Play begins past every standby. STOP is the session's from here, answered only where its readers always answered it; a held
	// boundary or a peer session's configuration took it earlier, where its own reader starts.
	if (!engine.stop_handed_over && !match.lobby.match_standby && !spectator.standby)
	{
		take_stop_request();
		if (engine.correction.enabled && !idm::check_unlocked<lv2_obj, lv2_mutex>(draw_signal_mutex_id))
			pbd_session_log.error("The game has no mutex 0x%x, so a correction cannot tell whether the draw thread holds a lock.", draw_signal_mutex_id);
	}
	if (prepare_live_boundary())
		return;
	if (fresh_boundary() && (segments().start_sync() || watcher().run_boundary(match_view)))
		return;
	// Play begins and the output fades in at the first live boundary past the start sync; a replay's sound waits for
	// its recorded game to begin.
	open_boundary_presentation();
	start_match_recording();
	if (fresh_boundary() && lobby().selection_waits_for_menu() && hold_game_overlay(engine.next_index))
		return;
	if (fresh_boundary() && lobby().start_set())
		return;
	// Loading can take a different number of ticks on each PC. Agree on the new segment's first index before
	// assigning inputs to it. A correction stays in its original segment.
	if (fresh_boundary() && segments().barrier(match_view))
		return;
	// A correction repeats earlier ticks while next_index stays at the boundary that triggered it.
	const u32 index = engine.reexecution.active() ? engine.reexecution.index() : engine.next_index;
	if (reclaim_session_history(index))
		return;
	if (claim_practice_history(index))
		return;
	// Exit gate, decided at the boundary of the tick whose screen handler runs next.
	if (fresh_boundary())
		pbd::fn_hook::rematch_vs_init_gate.store(engine.session.enabled && engine.session.gate.enabled && match.peer.enabled &&
													 match.lobby.rematch.straight_to_vs() &&
													 engine.session.segments.scene == pbd::supported_game::scene::mode_init,
			std::memory_order_release);
	if (fresh_boundary() && segments().exit_gate(index))
		return;
	if (engine.reexecution.active())
		segments().repeat_exit_gate(index);
	// Publish the boundary so generic function probes can attribute their events to a tick and a pass.
	if (pbd::fn_hook::requested())
		pbd::fn_hook::note_boundary(index, engine.reexecution.active());
	if (!engine.rows.practice_continuous && index >= engine.rows.extent())
	{
		finish(update_limit);
		return;
	}
	if (fresh_boundary())
		replays().finish_fast_playback(index);
	// The shared panel is the sole controller owner while visible and the only reader of the lobby set channel, polled
	// on every fresh boundary.
	if (hold_game_overlay(index))
		return;
	if (apply_replay_controls(index))
		return;
	if (run_practice_controls(index))
		return;
	// Practice can restart or place fighters without leaving this callback. A restore above
	// redispatches instead, with a new boundary and no observations carried over.
	if (practice.enabled)
		match_view = {};
	const auto start = session_clock::now();
	// Correction repeats overwrite the unpublished provisional row in place; a diagnostic repeat uses its own row.
	update_sample* const repeat = diagnostic_hooks::repeat_sample(engine);
	auto& row = repeat ? *repeat : engine.rows.claim_sample(index);
	if (choose_inputs(index, row, start))
		return;
	dispatch_tick(index, row, start);
}

bool pbd::session_runtime::boundary::apply_replay_controls(u32 index)
{
	// Replay controls: pause, frame step, speed and the controller taking a side, before this boundary's inputs are chosen.
	if (!playback.replay.controls || !fresh_boundary())
		return false;
	const auto result = replays().apply_controls(index);
	if (end_failed_restore())
		return true;
	if (result == replay_control_result::stopped)
	{
		pbd_session_log.warning("Emulation stopped while the replay was held at boundary %u.", index);
		finish(emulation_stopped);
	}
	return result != replay_control_result::go;
}

bool pbd::session_runtime::boundary::hold_game_overlay(u32 index)
{
	if (engine.game_overlay.enabled && fresh_boundary())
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
				peer().send(announce);
				last_send = session_clock::now();
			}
			peer().poll(announce);
			if (!match.peer.fault)
				return true;
			pbd_session_log.error("Guard '%s' failed while the in-game menu held boundary %u.", match.peer.fault, index);
			end_at_guard(match.peer.fault);
			return false;
		};
		const auto result = overlay_controls{engine, match, practice, ppu, lobby(), confirmed(), index, playback.replay.leave}.run(keep_peer);
		engine.callback.menu_closed();
		if (result == replay_control_result::stopped)
		{
			finish(emulation_stopped);
			return true;
		}
	}
	return false;
}
