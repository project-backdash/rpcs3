// The peer link at the boundary: which ticks run in lockstep, which received inputs are usable, the local input that
// is sent, the datagram sent and the datagrams received, and the digests both peers compare.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/display/pbd_settings_runtime.h"
#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "util/sysinfo.hpp"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

bool pbd::session_runtime::boundary::record_confirmed_hash(u32 boundary, s32 confirmed, const std::array<u64, 3>& hashes, bool deferred)
{
	using namespace pbd::confirmed_hash;
	return compare_and_record(boundary, static_cast<u32>(confirmed), hash_mask(confirmed),
		deferred ? arrival::deferred : arrival::immediate, engine.tick_at(confirmed).combat, hashes,
		[&](const comparison& proof)
		{
			const bool equal = proof.equal;
			if (deferred)
				match.peer.pending_hash_tick[static_cast<u32>(confirmed) % match.peer.pending_hash_tick.size()] = 0;
			match.peer.hash_checked = confirmed;
			if (deferred)
				match.peer.hash_deferred++;
			if (engine.live_stats)
				engine.live_pub.hash_check(confirmed, equal);
			if (const auto text = hash_row(proof, match.peer.hash_deferred))
				match.peer.file.write(text->data(), text->size());
			if (!equal)
			{
				const auto mismatch_record = mismatch_row(match.peer.session, match.peer.role, proof, utils::get_cpu_brand());
				match.peer.file.write(mismatch_record.data(), mismatch_record.size());
				match.peer.fault = "peer_confirmed_state_mismatch";
				write_mismatch_bundle(confirmed);
			}
		});
}

// Menu hashes default to none because character select retains install-specific state until a match loads its records.
u32 pbd::session_runtime::boundary::hash_mask(s64 t)
{
	return engine.session.enabled && t >= 0 && engine.history_contains(static_cast<u32>(t)) && !engine.match_at(static_cast<usz>(t)) ? engine.session.menu_hash_mask : 7u;
}

bool pbd::session_runtime::boundary::phase_lockstep(u32 i)
{
	if (engine.session.enabled && engine.history_contains(i) && !engine.match_at(i))
		return true;
	const bool late = engine.round_lifecycle && i > engine.last_fight_index + (match.peer.enabled ? match.peer.delay : diagnostic_hooks::ledger_delay(engine));
	// Fight-start prediction: from the start state's first actionable tick until the first fight boundary is detected
	// (at most 8 ticks).
	if (late && match.peer.enabled && match.peer.predict_fight_start && i >= match.peer.fight_start && i < match.peer.fight_start + 8 && engine.last_fight_index < match.peer.fight_start)
		return false;
	return late;
}

// Whether a peer session runs boundary i in lockstep: before the rollback window, or in a lockstep phase inside it.
bool pbd::session_runtime::boundary::peer_lockstep(u32 i)
{
	return i < match.peer.window_begin || diagnostic_hooks::past_peer_window(engine, match, i) || phase_lockstep(i);
}

// Lockstep entry resolves earlier mispredictions before executing the boundary.
// A correction retains its trigger's decision because last_fight_index moves during re-execution.
bool pbd::session_runtime::boundary::all_known_at(u32 now)
{
	return engine.reexecution.active ? engine.correction.all_known : phase_lockstep(now);
}

// Session barrier: the other peer has already entered the NEXT segment; its inputs past that segment's first index (its exit from this
// segment) will never come and count as neutral here (it holds at the barrier; this peer is still loading).
bool pbd::session_runtime::boundary::remote_left(u32 t)
{
	if (!engine.session.enabled || engine.session.segments.peer_newest <= engine.session.segments.number)
		return false;
	const u32 next = engine.session.segments.number + 1;
	return engine.session.segments.peer_number[next % 8] == next && t >= engine.session.segments.peer_index[next % 8];
}

bool pbd::session_runtime::boundary::peer_usable(u32 t, u32 now)
{
	if (remote_left(t))
		return true;
	if (engine.history.peer_remote_arrival[t] < 0)
		return false;
	// PBD_PEER_USE_ARRIVED: what has arrived is the truth and can be executed at once; the
	// confirmation scan, publishing and hashes below keep their delay-based schedule.
	if (match.peer.use_arrived)
		return true;
	return t < match.peer.window_begin || engine.history.lockstep_ticks[t] || now >= t + match.peer.delay || diagnostic_hooks::past_peer_window(engine, match, now) ||
	       (t < now && all_known_at(now));
}

u16 pbd::session_runtime::boundary::peer_remote_for(u32 t, u32 now)
{
	if (peer_usable(t, now))
		return engine.history.peer_remote_value[t];
	for (u32 k = t; k-- > 0;)
		if (peer_usable(k, now))
			return engine.history.peer_remote_value[k];
	return 0;
}

// With the throw break rule a row is confirmed only once the other PC's read-ahead words are usable; returns the first
// row from scan_from that is not.
u32 pbd::session_runtime::boundary::peer_first_unconfirmed(u32 now)
{
	const u32 unusable = peer_first_unusable(now);
	if (!engine.throw_break.on)
		return unusable;
	const u32 remote = 1 - match.peer.role;
	return pbd::throw_break::first_unconfirmed(match.peer.scan_from, unusable, [&](u32 t) -> const pbd::throw_break::lookahead_use&
		{
			return engine.sample_at(t).throw_break[remote].use;
		},
		[&](u32 source)
		{
			return source < engine.extent() && engine.history.peer_remote_arrival[source] >= 0 && peer_usable(source, now);
		});
}

// Whether a word the remote fighter read ahead at row t has arrived, is usable now and differs from the one the row ran.
bool pbd::session_runtime::boundary::peer_lookahead_wrong(u32 t, u32 now)
{
	if (!engine.throw_break.on)
		return false;
	return pbd::throw_break::known_misprediction(engine.sample_at(t).throw_break[1 - match.peer.role].use, [&](u32 source) -> std::optional<u16>
		{
			if (source >= engine.extent() || engine.history.peer_remote_arrival[source] < 0 || !peer_usable(source, now))
				return std::nullopt;
			return static_cast<u16>(mapped_mask(engine.history.peer_remote_value[source]));
		});
}

// A lockstep row is final once it runs, so wait for the words L ahead first; the other PC sends them before waiting, so
// neither depends on the other running first.
bool pbd::session_runtime::boundary::peer_lookahead_arrived(u32 index)
{
	if (!engine.throw_break.on || !index || !engine.history_contains(index - 1))
		return true;
	const u32 remote = 1 - match.peer.role;
	return pbd::throw_break::lookahead_arrived(engine.sample_at(index - 1).throw_break[remote], index, engine.throw_break.peer_lookahead[remote],
		[&](u32 source)
		{
			return source >= engine.extent() || engine.history.peer_remote_arrival[source] >= 0;
		});
}

// One point where local input is accepted. Its result is frozen before queuing/sending/recording; the remote value is never changed.
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"
#include "Emu/PBD/emulator/input/pbd_local_input.h"

u16 pbd::session_runtime::boundary::filter_local_sample(u16 raw, u32 source)
{
	return local_input_steps{*this, raw, source, raw}.run();
}

u16 pbd::session_runtime::boundary::scripted_local(u32 t, u32 boundary)
{
	const u16 raw = match.peer.role == 0 ? engine.input_at(t).p1 : engine.input_at(t).p2;
	// Start-skip disables the unconditional Start mask, not the local input check. The selector, the in-game selection's
	// countdowns and the leave chord still own the sample before it is frozen and sent, exactly as on the live-controller path.
	if (!engine.session.mask_start && !engine.session.start_skip && !match.lobby.selection &&
		!match.lobby.select_timer)
		return raw;
	if (!engine.history.live_fixed[t])
	{
		engine.history.live_inputs[t] = filter_local_sample(raw, t);
		engine.history.live_fixed[t] = 1;
	}
	return engine.history.live_inputs[t];
}

// The entry sample that feeds tick t (taken at boundary t - back), with the button bits of samples a shortened
// delay left without a tick merged in (see peer_state::live_state::entry_consumed_through).
u16 pbd::session_runtime::boundary::entry_value(u32 t, u32 back)
{
	if (t < engine.start_index + back || !engine.history.entry_sampled[t - back])
		return u16{0};
	const u32 source = t - back;
	u16 value = engine.history.entry_sample[source];
	if (match.peer.live.entry_consumed_any && source > match.peer.live.entry_consumed_through + 1)
	{
		u16 merged = 0;
		for (u32 k = match.peer.live.entry_consumed_through + 1; k < source; k++)
			if (engine.history.entry_sampled[k])
				merged |= engine.history.entry_sample[k] & 0x0fff;
		if (merged & ~value)
		{
			match.peer.live.entry_merged++;
			const auto text = fmt::format("{\"type\":\"sample_merge\",\"tick\":%u,\"source\":%u,\"skipped_from\":%u,\"value\":%u,\"merged_bits\":%u}\n",
				t, source, match.peer.live.entry_consumed_through + 1, value, merged & ~value);
			match.peer.file.write(text.data(), text.size());
		}
		value |= merged;
	}
	if (!match.peer.live.entry_consumed_any || source > match.peer.live.entry_consumed_through)
	{
		match.peer.live.entry_consumed_through = source;
		match.peer.live.entry_consumed_any = true;
	}
	return value;
}

void pbd::session_runtime::boundary::peer_send(u32 boundary)
{
#if defined(_WIN32) || defined(__linux__)
	peer_path_commands();
	pbd::peer_message::input_message m;
	m.role = match.peer.role;
	m.confirmed = match.peer.confirmed;
	if (match.peer.confirmed >= 0)
		m.combat = engine.tick_at(match.peer.confirmed).combat;
	// With a scheduled input delay D the owned values of ticks up to boundary + D are already fixed
	// (device reads up to boundary - 1) and are published ahead; the 16-tick window ends at the last such tick.
	append_outgoing_inputs(m, boundary);
	const u64 now_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
	const u32 echo_held_us = match.peer.link.last_recv_send_us ? static_cast<u32>(std::min<u64>(now_us - match.peer.link.last_recv_at_us, 0xffffffffu)) : 0u;
	// This peer's boundary, the announced input delay and its smoothed advantage for time sync.
	// Lobby sets and per-seat delay (friend rooms too) report this seat's current delay; per-seat delay also reports the
	// deepest rollback this PC saw lately, which the other seat's delay decides.
	const u32 opening = match.peer.role == 0 ? match.peer.delay_announce : 0u;
	const u32 rollback = match.peer.seat_delay ? std::max(match.peer.depth_current, match.peer.depth_previous) + 1 : 0u;
	const u32 delay = (match.lobby.set || match.peer.seat_delay) && (!match.peer.delay_auto || match.peer.delay_applied) ?
	                      pbd::set_delay::report(opening, match.peer.input_delay, rollback) :
	                      opening;
	m.sync = {match.peer.session, now_us, match.peer.link.last_recv_send_us, echo_held_us, boundary, delay,
		static_cast<s32>(std::clamp(match.peer.sync.adv_ewma, -1000.0, 1000.0) * 1000.0), match.peer.sync.adv_valid ? 1u : 0u};
	// The session segment this peer has entered and the one before it, so a one-boundary segment is not missed.
	m.segment = {engine.session.segments.number, engine.session.segments.index, engine.session.segments.scene, engine.session.segments.prev_index,
		engine.session.segments.prev_scene, engine.session.segments.counter, engine.session.segments.prev_counter, engine.session.segments.rank_stakes,
		engine.session.segments.prev_rank_stakes, engine.session.segments.records, engine.session.segments.prev_records,
		engine.session.segments.look_slot, engine.session.segments.prev_look_slot};
	// The exit gate: the gated segment, its first ready index + 1, and the index below which this
	// peer's readiness tests are all recorded.
	m.gate = {engine.session.gate.seg, engine.session.gate.ready, engine.session.gate.through};
	// The newest match start's stage digest, the newest options digest, the button map of the side this peer plays and the
	// newest segment state digest (each with its match, sequence or segment number; 0 = none yet).
	m.digests = {engine.session.digests.stage_match, engine.session.digests.stage, engine.session.digests.options_seq, engine.session.digests.options, engine.session.digests.own_map_valid ? 1u : 0u,
		engine.session.digests.own_map, engine.session.digests.segment_seg, engine.session.digests.segment};
	std::array<u8, pbd::peer_message::max_input_bytes> message;
	const usz size = pbd::peer_message::encode_input(m, message);
	if (match.peer.link.auth.retired())
		return;
	std::array<u8, pbd::peer_auth::maximum_bytes> authenticated;
	const auto sent_size = match.peer.link.auth.send(std::span(message).first(size), authenticated);
	if (!sent_size)
	{
		match.peer.fault = "peer_auth_write_failed";
		return;
	}
	const auto epoch = match.peer.link.auth.epoch();
	match.peer.link.recovery.sent(epoch, now_us);
	const auto active = match.peer.link.target.load();
	const auto sender = [&](const auto& endpoint)
	{
		return match.peer.link.relay_socket.sender(static_cast<pbd::socket::handle>(match.peer.link.socket_handle), pbd::peer_endpoint::is_loopback(endpoint));
	};
	const int result = pbd::peer_transport::send(sender(active), std::span(authenticated).first(sent_size), active);
	match.peer.link.recovery.send_result(result == static_cast<int>(sent_size), pbd::socket::send_error(result));
	match.peer.link.sent++;
	if (const auto candidate = pbd::peer_recovery::resend_target(match.peer.link.recovery.probe(epoch),
			match.peer.link.recovery.previous(epoch, now_us), match.peer.link.path_probe_turn))
	{
		// Separate authenticated sequences let a staged route prove itself even while the old route is faster.
		const auto probe_size = match.peer.link.auth.send(std::span(message).first(size), authenticated);
		if (probe_size)
		{
			const int probe_result = pbd::peer_transport::send(sender(*candidate), std::span(authenticated).first(probe_size), *candidate);
			match.peer.link.recovery.send_result(probe_result == static_cast<int>(probe_size), pbd::socket::send_error(probe_result));
			match.peer.link.sent++;
		}
	}
#endif
}

void pbd::session_runtime::boundary::peer_path_commands()
{
#if defined(_WIN32) || defined(__linux__)
	auto& link = match.peer.link;
	if (!link.path_reader || !match.lobby.channel || !link.auth.can_learn())
		return;
	const auto now = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
	if (now < link.path_poll_us)
		return;
	link.path_poll_us = now + 8000;
	const auto& identity = match.lobby.channel->identity();
	const auto epoch = link.auth.epoch();
	if (!link.recovery.matches(identity.session_id, identity.set_id, match.peer.session, epoch))
		link.recovery.configure({identity.session_id, identity.set_id, match.peer.session, epoch}, link.target.load(), now,
			static_cast<u16>(link.local_port), link.relay_local_port);
	const auto next = link.recovery.traffic().command_serial + 1;
	const auto text = link.path_reader->poll(next);
	if (!text.value)
	{
		if (text.error != "unavailable" && text.error != "read_failed")
			link.recovery.refuse(next, "invalid_document");
		return;
	}
	const auto parsed = pbd::peer_recovery::parse(*text.value, next);
	if (!parsed.value)
	{
		link.recovery.refuse(next, "invalid_document");
		return;
	}
	std::optional<pbd::peer_endpoint::endpoint> endpoint;
	if (parsed.value->action == pbd::peer_recovery::operation::stage)
		endpoint = pbd::peer_transport::address(parsed.value->address.c_str(), parsed.value->port);
	if (link.recovery.apply(*parsed.value, endpoint, [&link](const pbd::peer_endpoint::endpoint& target)
			{
				link.target.store(target);
			},
			now) &&
		parsed.value->action == pbd::peer_recovery::operation::commit)
	{
		link.endpoint_changes++;
		link.target_confirmed.store(true, std::memory_order_release);
	}
#endif
}

#if defined(_WIN32) || defined(__linux__)
#include "Emu/PBD/emulator/peer/pbd_peer_poll.h"
#endif

void pbd::session_runtime::boundary::peer_poll(u32 boundary)
{
#if defined(_WIN32) || defined(__linux__)
	peer_path_commands();
	peer_poll_steps{{match.peer, engine.session, engine.history, engine.start_index, engine.next_index,
						engine.live_stats, engine.live_pub, engine.written_through, !!engine.trace, engine.extent()},
		this, [](void* call, u32 at, s32 tick, const std::array<u64, 3>& hashes, bool deferred)
		{
			return static_cast<pbd::session_runtime::boundary*>(call)->record_confirmed_hash(at, tick, hashes, deferred);
		},
		boundary}
		.run();
#endif
}

// Sets both random-panel characters in the select from the session seed and segment. True when both words were written.
bool pbd::session_runtime::boundary::sync_random_panel(u32 segment_n)
{
	// The value is a character index 0..0x22; the roulette skips locked or unavailable characters at its next step, exactly
	// as it does for the stock rand() % N draw, so no availability test is needed here.
	u32 scene_word = 0;
	if (!read_word(pbd::supported_game::scene_address, scene_word) || scene_word != 3u)
		return false;
	const u32 base = engine.session.seed ^ (segment_n * 0x9e3779b1u) ^ 0x52414e44u;
	const u32 chosen0 = base % 0x23u, chosen1 = (base >> 7) % 0x23u;
	be_t<u32> w0 = chosen0, w1 = chosen1;
	constexpr u32 left_random_panel = game_address::select_record(0) + game_address::select_random_panel, right_random_panel = game_address::select_record(1) + game_address::select_random_panel;
	const bool ok = vm::try_access(left_random_panel, &w0, sizeof(w0), true) && vm::try_access(right_random_panel, &w1, sizeof(w1), true);
	if (ok && !pbd::character_rule::normalize(ppu, engine.generation))
	{
		match.peer.fault = "character_rule_unverified";
		return false;
	}
	if (ok)
		engine.session.random_panel_syncs++;
	pbd_session_log.warning("Session: random-panel sync at segment %u: characters %u / %u (%s)", segment_n, chosen0, chosen1, ok ? "ok" : "FAILED");
	return ok;
}

// SEGMENT STATE DIGEST: taken after a segment's syncs; exchanged in every datagram and compared by
// the parser as soon as the other peer's digest for the same segment arrives.
void pbd::session_runtime::boundary::take_segment_digest(u32 segment_n)
{
	u32 h = 0x811c9dc5u;
	const auto mix = [&](u32 v)
	{
		h ^= v;
		h *= 0x01000193u;
	};
	for (const u32 address : {game_address::selected_rows[0], game_address::selected_rows[1], game_address::select_record(0), game_address::select_record(0) + game_address::select_random_panel, game_address::select_record(1), game_address::select_record(1) + game_address::select_random_panel, pbd::supported_game::stage_address, pbd::supported_game::frame_counter, game_address::character_unlocks})
	{
		u32 w = 0;
		mix(read_word(address, w) ? w : 0xdeadbeefu);
	}
	const u32 r13 = static_cast<u32>(ppu.gpr[13]);
	u32 seed_word = 0;
	mix(read_word(r13 - pbd::supported_game::random_tls::seed_before_r13, seed_word) ? seed_word : 0xdeadbeefu);
	if (pbd::character_rule::banned(engine.generation))
		mix(0x4a494e50u);
	bool setup_complete = true;
	if (segment_n == 0)
	{
		// The session start also covers what each checkpoint took from its PC's game save.
		const auto setup = pbd::setup_digest::digest([](u32 address, std::span<u8> bytes)
			{
				return vm::try_access(address, bytes.data(), static_cast<u32>(bytes.size()), false);
			});
		mix(setup.save);
		mix(setup.record0);
		mix(setup.record1);
		// And the code target both translators compile for: one baseline unless a PC lacks AVX2 or FMA3,
		// which then compiles for itself and must not pair with the baseline.
#ifdef LLVM_AVAILABLE
		const std::string target = jit_compiler::cpu(g_cfg.core.llvm_cpu.to_string());
#else
		const std::string target = "none";
#endif
		u32 target_hash = 0x811c9dc5u;
		for (const char c : target)
			target_hash = (target_hash ^ static_cast<u8>(c)) * 0x01000193u;
		mix(target_hash);
		pbd_session_log.warning("Session: setup digest at the start: save %08x, records %08x / %08x, code target %s%s", setup.save,
			setup.record0, setup.record1, target, setup.complete ? "" : " (incomplete: guest memory unreadable)");
		setup_complete = setup.complete;
	}
	const u32 key = segment_n + 1; // the message treats 0 as "no digest yet", so segment 0 (the session start) is keyed 1
	engine.session.digests.segment_seg = key;
	engine.session.digests.segment = h;
	if (match.peer.enabled)
	{
		const auto cpu = segment_n == 0 ? ",\"cpu_model\":" + pbd::json::quoted(utils::get_cpu_brand()) : std::string{};
		const auto text = fmt::format("{\"type\":\"session_segment_digest\",\"segment\":%u,\"boundary\":%u,\"digest\":%u,\"session\":%u,\"role\":%u%s}\n",
			segment_n, engine.next_index, h, match.peer.session, match.peer.role, cpu);
		match.peer.file.write(text.data(), text.size());
		if (engine.session.digests.peer_segment_seg[key % 8] == key)
		{
			if (engine.session.digests.peer_segment[key % 8] != h)
			{
				pbd_session_log.error("Session: segment %u state digest %08x differs from the other peer's %08x (their message came first).", segment_n, h, engine.session.digests.peer_segment[key % 8]);
				match.peer.fault = pbd::setup_digest::segment_mismatch_guard(key);
			}
		}
	}
	// A start digest that could not read this PC's setup would compare unreadable bytes, so a peer session ends at its
	// start instead. Set last, so it names the cause even when the other PC's digest differs too.
	if (!setup_complete && match.peer.enabled)
	{
		pbd_session_log.error("Session: this PC's setup could not be read in full, so the session cannot start.");
		match.peer.fault = pbd::setup_digest::setup_unreadable_guard;
	}
}

#if defined(_WIN32) || defined(__linux__)
void pbd::session_runtime::boundary::append_outgoing_inputs(pbd::peer_message::input_message& m, u32 boundary)
{
	u32 last = std::min<u32>(boundary + match.peer.input_delay, engine.input_sequence.empty() ? 0 : static_cast<u32>(engine.extent()) - 1);
	// Scripted inputs have no future scene classification yet. Accept at the current boundary, then resend the frozen result.
	if (!match.peer.live.enabled && (engine.session.mask_start ||
										(match.lobby.selection && match.lobby.selection->active()) ||
										(match.lobby.select_timer && match.lobby.select_timer->selecting())))
		last = std::min(last, boundary);
	// Under the phase delay the window ends at the newest tick the push model has fixed (never below the boundary).
	const bool pushed = match.peer.live.enabled && (match.peer.phase_delay || pbd::fight_tape_enabled()) && match.peer.live.assigned_any;
	if (pushed)
		last = std::min<u32>(std::max(boundary, match.peer.live.assigned_through), engine.input_sequence.empty() ? 0 : static_cast<u32>(engine.extent()) - 1);
	u32 first = last >= 15 ? last - 15 : 0;
	// The options/map barrier sends transport metadata before boundary 0 has sampled the physical controller, so
	// those packets deliberately contain no owned-input entries (the format permits count == 0).
	const bool bootstrap_pending = match.peer.live.enabled && (match.peer.phase_delay || pbd::fight_tape_enabled()) && (match.peer.live.bootstrap_sample || pbd::fight_tape_enabled()) && !match.peer.live.assigned_any;
	// A tick lost in all 16 datagrams would never be resent; when the other peer's confirmation stalls for 250 ms every
	// other datagram carries the 16 ticks after it.
	{
		const u64 send_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
		const s64 needed = static_cast<s64>(match.peer.remote_confirmed) + 1;
		if (match.peer.remote_confirmed_us && send_us - match.peer.remote_confirmed_us > 250000 && needed < static_cast<s64>(first) && (match.peer.resend_toggle ^= 1))
		{
			first = static_cast<u32>(needed);
			last = std::min<u32>(last, first + 15);
		}
	}
	if (bootstrap_pending)
		match.peer.live.bootstrap_withheld++;
	for (u32 t = first; !bootstrap_pending && t <= last && t < engine.extent() && m.count < pbd::peer_message::max_inputs; t++)
	{
		// Publishes what the owned port executed: the live value for executed ticks, the device read of t-1-D ahead of
		// them.
		u16 value = 0;
		// A tick skipped at an alignment barrier resends the value published before it, or 0 if none, never a different
		// one.
		if (engine.session.enabled && pbd::update_source_was_skipped(t, engine.next_index, engine.sample_at(t).entry_seen))
			value = engine.history.live_fixed[t] ? engine.history.live_inputs[t] : u16{0};
		else if (!match.peer.live.enabled)
			value = scripted_local(t, boundary);
		else if (t <= boundary)
			value = static_cast<u16>(engine.sample_at(t).raw[match.peer.role]);
		else
		{
			// Freeze the published value; the first dispatch of tick t reuses it (live_fixed), so a
			// re-executed earlier tick's fresh device read can never change what the other peer already received.
			if (!engine.history.live_fixed[t] && pushed)
				break; // only the push model fixes ticks (the window above already ends there)
			if (!engine.history.live_fixed[t])
			{
				engine.history.live_inputs[t] = entry_value(t, match.peer.input_delay);
				engine.history.live_fixed[t] = 1;
			}
			value = engine.history.live_inputs[t];
		}
		m.inputs[m.count++] = {t, value};
	}
}
#endif
