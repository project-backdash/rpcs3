#include "stdafx.h"
#include "Emu/PBD/core/display/pbd_match_indicator_view.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_row_records.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/display/pbd_live_stats_publisher.h"
#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/match/pbd_select_band.h"
#include "Emu/PBD/core/match/pbd_set_leave.h"
#include "Emu/PBD/core/match/pbd_vs_cards.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/session/pbd_upstream_counters.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/PBD/emulator/session/pbd_end_codes.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/RSX/Utils/rsx_utils.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/System.h"

using namespace pbd::session_runtime;

pbd::rollback_session::rollback_session() noexcept = default;

pbd::rollback_session::~rollback_session()
{
	*this = thread_state::finished;
	*this = thread_state::destroying_context;
	// Finish outstanding saves after the last callback and before the other owners are released.
	if (m_practice)
		m_practice->store.reset();
}

void pbd::rollback_session::finish_channels()
{
	// The writer or its watch runs this after the owner leaves. Without either, teardown does it after all threads join.
	if (!m_engine || std::exchange(m_channels_finished, true))
		return;
	if (m_spectator->channel)
	{
		// Keep a more precise in-channel refusal or the player's own close, which the launcher does not restart.
		auto& watch = *m_spectator->channel;
		if (watch.healthy())
		{
			const u32 reason = m_engine->reason.load();
			if (reason == emulation_stopped && m_match->lobby.end.window_close)
				watch.close("window_closed");
			else
				watch.refuse(end_code(reason, m_engine->setup_failure, m_engine->guard_failure.load()));
		}
		if (!watch.flush())
			pbd_session_log.error("Spectator final report could not be written.");
	}
	if (m_match->lobby.set && !m_match->lobby.set->write_refusal())
		pbd_session_log.error("Lobby set: the final refusal could not be written.");
	// Classify the first termination request using its saved peer status, then publish after the channel's owner has drained.
	if (m_match->lobby.set && !m_match->lobby.leave_decided.exchange(true))
	{
		auto facts = m_match->lobby.end;
		// Without the failstop receiver nothing here watches the other PC, so the quit stands as made.
		facts.peer_watched = m_engine->session.failstop;
		if (pbd::lobby_set::leave_on_end(facts))
		{
			const char* cause = facts.window_close                            ? "window_closed" :
			                    m_engine->session.pending_end == user_stopped ? "start_select" :
			                                                                    "stop_request";
			if (m_match->lobby.set->leave_seat(cause) && m_match->lobby.channel->flush())
				pbd_session_log.warning("Lobby set: this player left the set (%s); leave_seat written.", cause);
			else
				pbd_session_log.error("Lobby set: the leave_seat event for %s could not be written.", cause);
		}
		else if (facts.user_stop || facts.window_close)
			pbd_session_log.warning("Lobby set: the session ended by %s after the other PC ended or went silent; no leave_seat (no result).",
				facts.window_close ? "the window's close" : "the player's stop");
	}
}

void pbd::rollback_session::finish_hud()
{
	pbd::match_indicators::output.clear();
	pbd::replay_viewer::presentation.enabled.store(0, std::memory_order_relaxed);
	pbd::replay_viewer::pointer_ui.clear();
	if (m_engine && m_match->lobby.selection)
		pbd::game_overlay::hide_selection();
	g_pbd_tick_undo_enabled.store(false, std::memory_order_release);
	// A correction clears these when it is done. One cut short by a failed guard, the match's end or a stop never
	// does, because observe() returns early from then on, and they would stay set for the rest of the process.
	g_pbd_replay_frame.store(false, std::memory_order_relaxed);
	if (m_engine)
	{
		m_engine->pacing.skip_draws.store(0u, std::memory_order_relaxed);
	}
}

void pbd::rollback_session::write_audio_health()
{
	if (m_engine && !m_engine->checkpoint.capture_directory.empty())
	{
		// cellAudio health totals for the whole run (per-correction deltas are in the correction_end rows).
		const auto text = pbd::json::object_writer{}
		                      .integer("audio_callbacks", g_pbd_audio_callbacks.load())
		                      .integer("audio_underruns", g_pbd_audio_underruns.load())
		                      .integer("audio_underrun_bytes", g_pbd_audio_underrun_bytes.load())
		                      .integer("audio_time_advances", g_pbd_audio_time_advances.load())
		                      .integer("audio_silence_blocks", g_pbd_audio_silence_blocks.load())
		                      .line();
		const auto path = pbd::env::to_utf8(m_engine->checkpoint.capture_directory / "audio-health.json");
		if (pbd::diagnostic_output out(path, fs::rewrite); out)
			out.write(text.data(), text.size());
	}
}

void pbd::rollback_session::write_dummy_health()
{
	if (m_engine && m_practice->dummy.enabled && !m_engine->checkpoint.capture_directory.empty())
	{
		u32 saved = 0, frames = 0;
		for (const auto& slot : m_practice->dummy.slots)
		{
			saved += !slot.frames.empty();
			frames += static_cast<u32>(slot.frames.size());
		}
		const auto text = pbd::json::object_writer{}
		                      .integer("schema", 1)
		                      .boolean("enabled", true)
		                      .integer("slots_saved", saved)
		                      .integer("saved_frames", frames)
		                      .integer("recordings", m_practice->dummy.recordings)
		                      .integer("plays", m_practice->dummy.plays)
		                      .integer("cycles", m_practice->dummy.cycles)
		                      .string("rng_source", "host_xorshift32")
		                      .boolean("guest_rng_used", false)
		                      .line();
		const auto path = pbd::env::to_utf8(m_engine->checkpoint.capture_directory / "practice-dummy-health.json");
		if (pbd::diagnostic_output out(path, fs::rewrite); out)
			out.write(text.data(), text.size());
	}
}

void pbd::rollback_session::write_input_policy()
{
	if (m_engine && m_engine->session.enabled && !m_engine->status_directory.empty())
	{
		const auto& session = m_engine->session;
		const auto text = pbd::json::object_writer{}
		                      .boolean("mask_start", session.mask_start)
		                      .integer("start_masked", session.start_masked)
		                      .string("mask_scope", "all_session_scenes")
		                      .integer("start_in_battle_executed", session.start_in_battle_executed)
		                      .boolean("start_skip", session.start_skip)
		                      .integer("start_fight_masked", session.start_fight_masked)
		                      .integer("start_passed", session.start_passed)
		                      .integer("select_masked", session.selects_masked)
		                      .integer("leave_hold_samples", session_leave_hold_ticks)
		                      .string("pending_end", session.pending_end == collecting ? "none" : reason_text(session.pending_end))
		                      .line();
		if (!pbd::launcher_files::publish(m_engine->status_directory / "session-input-policy.json", text))
			pbd_session_log.error("Session input policy end record could not be published.");
	}
}

void pbd::rollback_session::send_session_end(u32 reason)
{
#if defined(_WIN32) || defined(__linux__)
	// Nothing answers this message. One bad moment of the link loses all that is sent in it, so the notices are spread over
	// 100 ms and go to every path of the match.
	constexpr u32 notices = 5;
	constexpr std::chrono::milliseconds notice_interval{25};
	if (m_engine)
	{
		auto& link = m_match->peer.link;
		std::lock_guard socket_lock(link.socket_mutex);
		if (m_engine->session.enabled && m_match->peer.enabled && m_engine->session.failstop && (link.socket_handle != ~u64{0} || link.end_transport) &&
			!m_engine->session.end_sent.exchange(true))
		{
			const auto message = pbd::peer_message::encode_end({m_match->peer.role, m_match->peer.session, reason, pbd::fn_hook::current_tick.load()});
			const auto notify = [&](const pbd::peer_endpoint::endpoint& endpoint)
			{
				// Each datagram has its own sequence: one that comes by a path the other PC refuses must not use up another's.
				std::array<u8, pbd::peer_auth::maximum_bytes> authenticated;
				if (const auto size = link.auth.send(message, authenticated))
				{
					const auto bytes = std::span(authenticated).first(size);
					if (link.end_transport)
						link.end_transport(bytes, endpoint);
					else
						link.send(bytes, endpoint);
				}
			};
			const auto epoch = link.auth.epoch();
			for (u32 notice = 0; notice < notices; ++notice)
			{
				if (notice)
					link.wait_between_notices(notice_interval);
				notify(link.target.load());
				if (const auto candidate = link.recovery.probe(epoch))
					notify(*candidate);
				if (const auto previous = link.recovery.previous(epoch, link.end_time_us()))
					notify(*previous);
			}
		}
	}
#endif
}

bool pbd::session_runtime::write_peer_stop(peer_state::link_state& link, u32 role, u32 session, const std::filesystem::path& directory, const char* reason,
	u32 remote_reason, u32 remote_tick, u64 last_valid_us, const std::function<bool()>& current) noexcept
{
	// The receiver's silence, recovery and end watches and the record writer's stall watch share one record. The first one
	// written stands; a record that cannot be written leaves the next notice free to try.
	try
	{
		std::lock_guard lock(link.stop_mutex);
		if (link.stop_recorded.load(std::memory_order_relaxed))
			return false;
		const auto text = pbd::json::object_writer{}
		                      .integer("schema", 1)
		                      .string("reason", reason)
		                      .integer("peer_role", 1 - role)
		                      .integer("session", session)
		                      .integer("remote_reason", remote_reason)
		                      .integer("remote_tick", remote_tick)
		                      .integer("last_valid_receive_us", last_valid_us)
		                      .line();
		// Moved into place whole: the launcher watches for this file and may read it at any moment. An earlier session's
		// record in the same folder is replaced.
		const auto path = pbd::env::to_utf8(directory / "session-peer-stop.json");
		fs::pending_file out(path);
		bool withdrawn = false;
		const auto publish = [&]
		{
			withdrawn = current && !current();
			return !withdrawn;
		};
		if (!out.file || out.file.write_checked(text.data(), text.size()) != text.size() || !out.commit(true, true, publish))
		{
			if (!withdrawn && !link.stop_failure_logged.exchange(true))
				pbd_session_log.error("Peer stop record not written: file open, write or commit failed.");
			return false;
		}
		// The host can act on a committed timeout even if traffic resumes before the next poll.
		link.stop_noticed.store(true, std::memory_order_release);
		link.stop_recorded.store(true, std::memory_order_release);
		return true;
	}
	catch (...)
	{
		// The next notice tries again, so only the first failure is logged.
		if (!link.stop_failure_logged.exchange(true))
			pbd_session_log.error("Peer stop record not written: %s", pbd::current_exception_text());
		return false;
	}
}

void pbd::rollback_session::restore_session_presentation()
{
	if (m_engine && m_playback->replay.fast.active)
		end_replay_fast(m_engine->pacing, *m_playback, pbd::fn_hook::current_tick.load(), m_engine->session.matches);
	if (m_engine)
		pbd::host_pace::put_back(m_engine->pacing);
	if (m_engine && m_spectator->channel)
	{
		rsx::set_native_ui_flip();
		g_disable_frame_limit = m_spectator->saved_frame_limit_disabled;
		m_engine->pacing.skip_draws.store(m_spectator->saved_skip_draws, std::memory_order_release);
		m_engine->pacing.resume_exact_withhold(m_spectator->saved_exact_withhold);
		pbd::player_volume::restore();
		pbd::corner_chat::clear();
		pbd::vs_cards::hide(m_engine->generation);
	}
	if (m_engine && m_engine->game_overlay.audio_muted)
	{
		pbd::player_volume::restore();
		m_engine->game_overlay.audio_muted = false;
		m_match->lobby.selection_audio_muted = false;
	}
	if (m_engine && m_match->lobby.channel)
		pbd::corner_chat::clear();
	if (m_engine && m_match->lobby.select_timer)
		pbd::select_band::hide(m_engine->generation);
	if (m_engine && m_match->lobby.channel)
		pbd::vs_cards::hide(m_engine->generation);
	if (m_engine && m_engine->game_overlay.enabled)
		pbd::game_overlay::publish({});
	if (m_engine && m_practice->enabled)
		m_practice->end_presentation();
	if (m_engine && m_practice->dummy.audio_muted)
	{
		pbd::player_volume::restore();
		m_practice->dummy.audio_muted = false;
	}
	if (m_engine && m_playback->replay.controls && (m_playback->replay.speed || m_playback->replay.paused))
		pbd::player_volume::restore();
	if (m_engine)
		m_engine->writes.release();
}

void pbd::session_runtime::finish(rollback_engine& engine, peer_match& match, u32 reason, const char* guard, guard_record record) noexcept
{
	// Host and output threads may request termination while the owner is still running.
	// Stop accepting callbacks before publishing the reason. The writer also waits for the last callback to leave.
	engine.active.store(false);
	std::lock_guard lock(match.lobby.end_mutex);
	if (engine.reason.load() != collecting)
		return;
	if (guard)
		(record == guard_record::code ? engine.guard_failure : engine.guard_detail).store(guard);
	if (reason == guard_failed && match.peer.fault)
	{
		const char* missing = nullptr;
		engine.guard_failure.compare_exchange_strong(missing, match.peer.fault);
	}
	auto& facts = match.lobby.end;
	facts.user_stop = reason == user_stopped;
	facts.window_close = reason == emulation_stopped && pbd::session_mode::window_closed_by_player();
	facts.still_collecting = true;
	facts.peer_ended = match.peer.link.stop_noticed.load(std::memory_order_acquire);
	facts.peer_heard_us = match.peer.link.last_valid_us.load(std::memory_order_acquire);
	facts.now_us = match.peer.link.end_time_us();
	engine.reason.store(reason);
}

void pbd::session_runtime::defer_guard_end(rollback_engine& engine, const char* name) noexcept
{
	engine.session.pending_end = guard_failed;
	engine.guard_failure.store(name);
}

void pbd::rollback_session::finish(u32 reason) noexcept
{
	if (m_engine)
		session_runtime::finish(*m_engine, *m_match, reason);
}

void pbd::rollback_session::finalize() noexcept
{
	if (std::exchange(m_finalized, true))
		return;
	const u32 reason = m_engine ? m_engine->reason.load() : emulation_stopped;
	// A checkpoint load may retire a callback before the resident replay starts.
	if (m_engine)
		pbd::held_presentation::output().end();
	finish_channels();
	finish_hud();
	pbd::move_observer::finish();
	const std::filesystem::path empty;
	pbd::fn_hook::write_report(m_engine ? m_engine->checkpoint.capture_directory : empty);
	pbd::try_optional([&] { write_audio_health(); });
	if (m_engine && m_practice->enabled)
		m_practice->inputs.flush();
	pbd::try_optional([&] { write_dummy_health(); });
	if (m_engine)
		m_engine->drain_match_summaries(&m_match->peer);
	pbd::try_optional([&] { write_input_policy(); });
	if (m_engine)
		session_runtime::write_host_timing(m_engine->host_timing, m_engine->correction, m_engine->writes, m_engine->next_index, m_match->peer.prediction, true);
	send_session_end(reason);
	// Every thread that writes the correction journal has joined: drain it, close it with its summary row. After the end
	// notice, so a stalled disk never delays it to the other PC.
	if (m_engine)
		m_engine->correction.file.close();
	restore_session_presentation();
	g_pbd_takeover_anchor_live.store(false, std::memory_order_release);
	if (m_engine)
	{
		auto& pacing = m_engine->pacing;
		pacing.armed.store(0);
		pacing.credits.store(0);
		pacing.player_rate.store(0, std::memory_order_release);
		pacing.slew_us.store(0);
		pacing.exact.store(0);
		m_playback->match_replay.live.close_incomplete(reason_text(m_engine->reason.load()));
		if (m_engine->live_stats)
			pbd::live_stats::publish_end(reason_text(m_engine->reason.load()));
	}
}

void pbd::rollback_session::invalidate() noexcept
{
	finish(hook_invalidated);
}

void pbd::rollback_session::operator=(thread_state state) noexcept
{
	if (state == thread_state::aborting || state == thread_state::finished || state == thread_state::destroying_context)
	{
		std::lock_guard setup_lock(m_setup_mutex);
		m_stopping = true;
		finish(emulation_stopped);
		if (state != thread_state::aborting && m_engine && m_engine->writer.joinable())
			m_engine->writer.join();
		if (m_engine)
		{
			m_match->peer.rx.stop.store(true, std::memory_order_release);
			m_match->lobby.return_stop.request_stop();
		}
		if (state != thread_state::aborting && m_engine && m_match->peer.rx.thread.joinable())
			m_match->peer.rx.thread.join();
#if defined(_WIN32) || defined(__linux__)
		if (state != thread_state::aborting && m_engine)
		{
			// An exceptional writer exit may precede the final owner callback.
			while (m_engine->callback.inside())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
#endif
		// System sends this phase only after every emulation thread has joined.
		// Function callbacks can produce rows outside the session callback, so finished alone is insufficient.
		if (state == thread_state::destroying_context)
		{
			finalize();
#if defined(_WIN32) || defined(__linux__)
			if (m_engine)
				m_match->peer.link.release_transport();
#endif
		}
	}
}

void pbd::rollback_session::observe(ppu_thread& ppu, u32 pc) noexcept
{
	if (ppu.id != pbd::supported_game::main_ppu_id || !m_engine)
		return;
	if (pbd::practice::native::in_native_call())
		return;
	run_boundary(ppu, pc);
	// Every way out of the boundary leads here, after the correction's leases have unwound.
	park_after_end(ppu);
}

void pbd::rollback_session::park_after_end(ppu_thread& ppu) noexcept
{
	auto& engine = *m_engine;
	if (!engine.session.enabled || !engine.session.failstop || engine.reason.load() == collecting || Emu.IsStopped())
		return;
	const memory_wait away{ppu};
	// The host ends the process while the owner is parked, so finalize() never runs. The end notice goes out here, or from the
	// record writer when that comes to it first; the second of the two finds it sent.
	send_session_end(engine.reason.load());
	// No tick is left to record, so the move trace's writer can finish its file and report it closed.
	pbd::move_observer::finish();
	write_host_timing(engine.host_timing, engine.correction, engine.writes, engine.next_index, m_match->peer.prediction, true);
	pbd_session_log.warning("session ended (%s): gameplay owner parked until host shutdown", reason_text(engine.reason.load()));
	engine.release_callback();
	// The closing host_timing row can follow the summary the session's end already waited for, when the end came
	// between two callbacks. This thread parks anyway: let it wait a short time for the journal's summary to cover it.
	engine.correction.finish_journal();
	while (!(ppu.state & (cpu_flag::exit + cpu_flag::req_exit)) && !Emu.IsStopped())
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void pbd::rollback_session::run_boundary(ppu_thread& ppu, u32 pc) noexcept
{
	auto& engine = *m_engine;
	if (!engine.active.load())
		return;
	engine.callback.enter();
	if (!engine.active.load())
	{
		engine.release_callback();
		return;
	}
	engine.correction.callbacks.enter();
	engine.writes.set_owner_stack(ppu.stack_addr, ppu.stack_size);
	struct hook_scope_t
	{
		correction_state& correction;
		u32 pc;
		~hook_scope_t()
		{
			if (correction.window.open())
				correction.callbacks.leave(pc);
		}
	} hook_scope{engine.correction, pc};
	engine.callback.entered_at(engine.now_ns());

	session_runtime::boundary{engine, *m_match, *m_playback, *m_practice, *m_spectator, ppu, pc}.run();
}

namespace pbd::session_runtime
{
	// Everything the live recording builds, its inputs included. Run only through configure_live_recording.
	static void start_live_recording(rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice)
	{
		const auto trace_environment = engine.configuration.path("PBD_TICK_TRACE");
		std::array<pbd::live_replay::player, 2> players{{{"local-left", "Player 1"}, {"local-right", "Player 2"}}};
		if (match.lobby.channel)
		{
			const auto& identity = match.lobby.channel->identity();
			players = {{{identity.left.member_id, identity.left.name}, {identity.right.member_id, identity.right.name}}};
		}
		const bool checkpoint_source = playback.replay.session_replay && !match.peer.enabled && !playback.replay.controls &&
		                               switch_is(diagnostic_switch(engine.configuration, "PBD_TEST_REPLAY_V2_RECORD_SOURCE"), "1");
		// A LIVE recording needs the run directory, not the optional page-probe capture.
		// Retain the existing journal location when that capture is already enabled.
		const auto recording_root = engine.checkpoint.capture_directory.empty() && !trace_environment.empty() ?
		                                trace_environment.parent_path() :
		                                engine.checkpoint.capture_directory;
		if (!playback.match_replay.live.configure(engine.generation, recording_root, engine.session.enabled, engine.round_lifecycle,
				(playback.replay.session_replay && !checkpoint_source) || practice.enabled || pbd::direct_match::requested(),
				engine.session.seed, std::move(players), checkpoint_source))
			pbd_session_log.warning("Replay recording unavailable; gameplay continues.");
		if (match.lobby.friend_plates)
			playback.match_replay.live.record_player_names([&match]
				{
					return pbd::player_plates::replay_names(match.lobby.friend_shown);
				});
		// Each game's start records the PLAYER DATA numbers a lobby set's bars show.
		playback.match_replay.live.record_player_stats([&match]
			{
				return match.lobby.records_shown;
			});
		playback.match_replay.live.record_custom_looks([&match]
			{
				return match.lobby.looks_shown;
			});
		playback.match_replay.live.record_throw_break([&engine](bool round)
			{
				return throw_break_round_start(engine.throw_break, engine.rows, round);
			});
	}
} // namespace pbd::session_runtime

void pbd::session_runtime::configure_live_recording(rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice)
{
	if (!pbd::live_replay::requested())
		return;
	// A failure anywhere in the recording's setup costs the recording alone.
	if (!pbd::try_optional([&]
			{
				start_live_recording(engine, match, playback, practice);
			}))
	{
		playback.match_replay.live.close_incomplete("setup_failed");
		pbd_session_log.warning("Replay recording unavailable; gameplay continues.");
	}
}
