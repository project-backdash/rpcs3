#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/core/util/pbd_json.h"

pbd::rollback_session::rollback_session() noexcept = default;

pbd::rollback_session::~rollback_session()
{
	*this = thread_state::finished;
	*this = thread_state::destroying_context;
	// Finish outstanding saves after the last callback and before the other owners are released.
	if (m_practice)
		m_practice->store.reset();
}

void pbd::rollback_session::finish_lobby_leave()
{
	// Classify the first termination request using its saved peer status, then publish after the channel's owner has drained.
	if (m_engine && m_match->lobby.set && !m_match->lobby.leave_decided.exchange(true))
	{
		auto facts = m_match->lobby.end;
		// Without the failstop receiver nothing here watches the other PC, so the quit stands as made.
		facts.peer_watched = m_engine->session.failstop;
		if (pbd::lobby_set::leave_on_end(facts))
		{
			const char* cause = facts.window_close                            ? "window_closed" :
			                    m_engine->session.pending_end == user_stopped ? "start_select" :
			                                                                    "stop_request";
			if (m_match->lobby.set->leave_seat(cause))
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
	pbd::replay_viewer::presentation.enabled.store(0, std::memory_order_relaxed);
	pbd::replay_viewer::pointer_ui.clear();
	if (m_engine && m_match->lobby.selection)
	{
		auto panel = pbd::game_overlay::load();
		if (panel.selection_transition)
		{
			panel.selection_transition = false;
			panel.visible = false;
			pbd::game_overlay::publish(panel);
		}
	}
	g_pbd_tick_undo_enabled.store(false, std::memory_order_release);
	// The two in-window clears are unreachable once m_active is false (observe returns early), so without this a
	// guard failure, match end or emulation stop would leave the replay flag set for the rest of the process.
	g_pbd_replay_timing.store(false, std::memory_order_relaxed);
	g_pbd_replay_frame.store(false, std::memory_order_relaxed);
	if (m_engine)
		m_engine->pacing.skip_draws.store(0u, std::memory_order_relaxed);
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
		const auto path = (m_engine->checkpoint.capture_directory / "audio-health.json").u8string();
		if (pbd::diagnostic_output out(std::string(path.begin(), path.end()), fs::rewrite); out)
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
		const bool test_complete = diagnostic_hooks::dummy_test_complete(*m_practice);
		const auto text = pbd::json::object_writer{}
		                      .integer("schema", 1)
		                      .boolean("enabled", true)
		                      .integer("slots_saved", saved)
		                      .integer("saved_frames", frames)
		                      .integer("recordings", m_practice->dummy.recordings)
		                      .integer("plays", m_practice->dummy.plays)
		                      .integer("cycles", m_practice->dummy.cycles)
		                      .boolean("test_complete", test_complete)
		                      .string("rng_source", "host_xorshift32")
		                      .boolean("guest_rng_used", false)
		                      .line();
		const auto path = (m_engine->checkpoint.capture_directory / "practice-dummy-health.json").u8string();
		if (pbd::diagnostic_output out(std::string(path.begin(), path.end()), fs::rewrite); out)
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
		if (!pbd::spectator_standby::publish(m_engine->status_directory / "session-input-policy.json", text))
			pbd_session_log.error("Session input policy end record could not be published.");
	}
}

void pbd::rollback_session::send_session_end(u32 reason)
{
#if defined(_WIN32) || defined(__linux__)
	if (m_engine)
	{
		std::lock_guard socket_lock(m_match->peer.link.socket_mutex);
		if (m_engine->session.enabled && m_match->peer.enabled && m_engine->session.failstop && m_match->peer.link.socket_handle != ~u64{0} && !m_engine->session.end_sent.exchange(true))
		{
			const auto message = pbd::peer_message::encode_end({m_match->peer.role, m_match->peer.session, reason, pbd::fn_hook::current_tick.load()});
			std::array<u8, pbd::peer_auth::maximum_bytes> authenticated;
			const auto size = m_match->peer.link.auth.send(message, authenticated);
			const auto endpoint = m_match->peer.link.target.load();
			const auto sender = m_match->peer.link.relay_socket.sender(static_cast<pbd::socket::handle>(m_match->peer.link.socket_handle), pbd::peer_endpoint::is_loopback(endpoint));
			for (u32 attempt = 0; attempt < 5; attempt++)
				if (size)
				{
					const int result = pbd::peer_transport::send(sender, std::span(authenticated).first(size), endpoint);
					m_match->peer.link.recovery.send_result(result == static_cast<int>(size), pbd::socket::send_error(result));
				}
		}
	}
#endif
}

bool pbd::session_runtime::write_peer_stop(peer_state& peer, const std::filesystem::path& directory, const char* reason, u32 remote_reason, u32 remote_tick, u64 last_valid_us) noexcept
{
	// The receiver's silence, recovery and end watches and the record writer's stall watch share one record. The first one
	// written stands; a record that cannot be opened leaves the next notice free to try.
	try
	{
		std::lock_guard lock(peer.link.stop_mutex);
		if (peer.link.stop_recorded.load(std::memory_order_relaxed))
			return false;
		const auto text = pbd::json::object_writer{}
		                      .integer("schema", 1)
		                      .string("reason", reason)
		                      .integer("peer_role", 1 - peer.role)
		                      .integer("session", peer.session)
		                      .integer("remote_reason", remote_reason)
		                      .integer("remote_tick", remote_tick)
		                      .integer("last_valid_receive_us", last_valid_us)
		                      .line();
		const auto path = (directory / "session-peer-stop.json").u8string();
		fs::file out(std::string(path.begin(), path.end()), fs::rewrite);
		if (!out)
			return false;
		if (out.write_checked(text.data(), text.size()) != text.size())
			return false;
		peer.link.stop_recorded.store(true, std::memory_order_release);
		return true;
	}
	catch (...)
	{
		return false;
	}
}

void pbd::rollback_session::restore_session_presentation()
{
	if (m_engine && m_playback->replay.fast.active)
		end_replay_fast(*m_engine, *m_playback, pbd::fn_hook::current_tick.load());
	if (m_engine && m_spectator->channel)
	{
		// The watch ends with the session's first end and its code; the player's own close is a stop the launcher does
		// not restart.
		auto& watch = *m_spectator->channel;
		if (watch.healthy())
		{
			const u32 reason = m_engine->reason.load();
			if (reason == emulation_stopped && m_match->lobby.end.window_close)
				watch.close("window_closed");
			else
				watch.refuse(end_code(reason, m_engine->setup_failure, m_engine->guard_failure.load()));
		}
		rsx::set_native_ui_flip();
		g_cfg.video.vblank_rate.set(m_spectator->saved_vblank);
		g_disable_frame_limit = m_spectator->saved_frame_limit_disabled;
		m_engine->pacing.skip_draws.store(m_spectator->saved_skip_draws, std::memory_order_release);
		m_engine->pacing.resume_exact_withhold(m_spectator->saved_exact_withhold);
		m_engine->pacing.vblank_request.store(static_cast<u32>(m_spectator->saved_vblank), std::memory_order_release);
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
	if (m_engine && m_practice->rewind)
		m_practice->end_presentation();
	if (m_engine && m_practice->dummy.audio_muted)
	{
		pbd::player_volume::restore();
		m_practice->dummy.audio_muted = false;
	}
	if (m_engine && m_playback->replay.controls && (m_playback->replay.speed || m_playback->replay.paused))
	{
		g_cfg.video.vblank_rate.set(m_playback->replay.fast.saved_vblank);
		m_engine->pacing.vblank_request.store(static_cast<u32>(m_playback->replay.fast.saved_vblank), std::memory_order_release);
		pbd::player_volume::restore();
	}
	if (m_engine && m_engine->fault.armed_all)
		m_engine->fault_disarm_all();
}

void pbd::session_runtime::finish(rollback_engine& engine, peer_match& match, u32 reason) noexcept
{
	// Host and output threads may request termination while the owner is still running.
	// Stop accepting callbacks before publishing the reason; read owner state only after thread joins.
	engine.active.store(false);
	if (reason == guard_failed && match.peer.fault)
	{
		const char* missing = nullptr;
		engine.guard_failure.compare_exchange_strong(missing, match.peer.fault);
	}
	pbd::lobby_set::end_facts facts;
	facts.user_stop = reason == user_stopped;
	facts.window_close = reason == emulation_stopped && pbd::session_mode::window_closed_by_player();
	facts.still_collecting = true;
	facts.peer_ended = match.peer.link.stop_noticed.load(std::memory_order_acquire);
	facts.peer_heard_us = match.peer.link.last_valid_us.load(std::memory_order_acquire);
	facts.now_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
	u32 expected = collecting;
	// Gather only atomic facts before reception can stop. The winning caller owns this snapshot until all callers join.
	if (engine.reason.compare_exchange_strong(expected, reason))
		match.lobby.end = facts;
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
	finish_lobby_leave();
	finish_hud();
	pbd::move_observer::finish();
	if (pbd::fn_hook::requested())
		pbd::fn_hook::write_report(m_engine ? m_engine->checkpoint.capture_directory : std::filesystem::path());
	write_audio_health();
	if (m_engine && m_practice->rewind)
		m_practice->inputs.flush();
	write_dummy_health();
	if (m_engine && m_engine->match_summary.active)
		session_runtime::finish_match_summary(*m_engine, *m_match, false);
	write_input_policy();
	if (m_engine)
		session_runtime::write_host_timing(*m_engine, *m_match, true);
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
		m_engine->direct_match.stop_round_request();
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
			m_match->peer.rx.stop.store(true, std::memory_order_release);
		if (state != thread_state::aborting && m_engine && m_match->peer.rx.thread.joinable())
			m_match->peer.rx.thread.join();
#if defined(_WIN32) || defined(__linux__)
		if (state != thread_state::aborting && m_engine)
		{
			// An exceptional writer exit may precede the final owner callback.
			while (m_engine->in_callback.load())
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
	auto& engine = *m_engine;
	// Injected preference callbacks cannot reenter the input observer while its first-boundary state is pending.
	if (engine.sound_options.in_guest_call())
		return;
	// An ended session never returns to local play; this runs after the correction's leases unwind.
	struct session_end_scope_t
	{
		rollback_session& session;
		rollback_engine& engine;
		peer_match& match;
		ppu_thread& ppu;
		~session_end_scope_t()
		{
			if (!engine.session.enabled || !engine.session.failstop || engine.reason.load() == collecting || Emu.IsStopped())
				return;
			// The host ends the process while the owner is parked, so finalize() never runs. The end notice goes out here,
			// on the thread that sends every other datagram of the session; finalize() then finds it sent.
			session.send_session_end(engine.reason.load());
			write_host_timing(engine, match, true);
			pbd_session_log.warning("session ended (%s): gameplay owner parked until host shutdown", reason_text(engine.reason.load()));
			engine.in_callback.store(false);
			vm::temporary_unlock(ppu);
			// The closing host_timing row can follow the summary the session's end already waited for, when the end came
			// between two callbacks. This thread parks anyway: give the journal a bounded wait for a summary covering it.
			engine.correction.file.finish();
			while (!(ppu.state & (cpu_flag::exit + cpu_flag::req_exit)) && !Emu.IsStopped())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	} session_end_scope{*this, engine, *m_match, ppu};
	if (!engine.active.load())
		return;
	engine.in_callback.store(true);
	if (!engine.active.load())
	{
		engine.in_callback.store(false);
		return;
	}
	engine.correction.window.scope_start = session_clock::now();
	if (!engine.fault.owner_stack_hi)
	{
		engine.fault.owner_stack_lo = ppu.stack_addr;
		engine.fault.owner_stack_hi = ppu.stack_addr + ppu.stack_size;
	}
	struct hook_scope_t
	{
		correction_state& correction;
		u32 pc;
		~hook_scope_t()
		{
			if (!correction.window.open)
				return;
			const u64 ns = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - correction.window.scope_start).count();
			correction.window.hook_ns += ns;
			for (auto& e : correction.window.hook_by_pc)
				if (e[0] == pc || !e[0])
				{
					e[0] = pc;
					e[1] += ns;
					e[2]++;
					break;
				}
		}
	} hook_scope{engine.correction, pc};
	engine.callback_ns = engine.now_ns();
	engine.last_callback_ns.store(engine.callback_ns | 1, std::memory_order_relaxed);

	session_runtime::boundary{engine, *m_match, *m_playback, *m_practice, *m_spectator, ppu, pc}.run();
}

void pbd::session_runtime::configure_live_recording(rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice)
{
	const auto trace_environment = engine.configuration.path("PBD_TICK_TRACE");
	std::array<pbd_live_replay::player, 2> players{{{"local-left", "Player 1"}, {"local-right", "Player 2"}}};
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
			(playback.replay.session_replay && !checkpoint_source) || practice.rewind || pbd_direct_match::requested(),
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
			return throw_break_round_start(engine, round);
		});
}
