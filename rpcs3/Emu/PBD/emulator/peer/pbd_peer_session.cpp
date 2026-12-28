#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/input/pbd_local_input.h"

// One point where local input is accepted. Its result is frozen before queuing/sending/recording; the remote value is never changed.
u16 pbd::session_runtime::peer_session::filter_local_sample(u16 raw, u32 source)
{
	return local_input_steps{engine, match, lobby, raw, source, raw}.run();
}

u16 pbd::session_runtime::peer_session::scripted_local(u32 t, u32 boundary)
{
	const u16 raw = match.peer.role == 0 ? engine.rows.input_at(t).p1 : engine.rows.input_at(t).p2;
	// Start-skip disables the unconditional Start mask, not the local input check. The selector, the in-game selection's
	// countdowns and the leave chord still own the sample before it is frozen and sent, exactly as on the live-controller path.
	if (!engine.session.mask_start && !engine.session.start_skip && !match.lobby.selection &&
		!match.lobby.select_timer)
		return raw;
	if (!engine.rows.live_fixed[t])
	{
		engine.rows.live_inputs.claim(t) = filter_local_sample(raw, t);
		engine.rows.live_fixed.claim(t) = 1;
	}
	return engine.rows.live_inputs[t];
}

// The entry sample that feeds tick t (taken at boundary t - back), with the button bits of samples a shortened
// delay left without a tick merged in (see peer_state::live_state::entry_consumed_through).
u16 pbd::session_runtime::peer_session::entry_value(u32 t, u32 back)
{
	if (t < back || !engine.rows.entry_sampled[t - back])
		return u16{0};
	const u32 source = t - back;
	u16 value = engine.rows.entry_sample[source];
	if (match.peer.live.entry_consumed_any && source > match.peer.live.entry_consumed_through + 1)
	{
		u16 merged = 0;
		for (u32 k = match.peer.live.entry_consumed_through + 1; k < source; k++)
			if (engine.rows.entry_sampled[k])
				merged |= engine.rows.entry_sample[k] & pad_bits::buttons;
		if (merged & ~value)
		{
			match.peer.live.entry_merged++;
			const auto text = pbd::json::object_writer{}
			                      .string("type", "sample_merge")
			                      .integer("tick", t)
			                      .integer("source", source)
			                      .integer("skipped_from", match.peer.live.entry_consumed_through + 1)
			                      .integer("value", value)
			                      .integer("merged_bits", merged & ~value)
			                      .line();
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

u32 pbd::session_runtime::peer_session::announced_delay()
{
	const u32 opening = match.peer.role == 0 ? match.peer.delay.announce : 0u;
	const bool reports_seat = match.lobby.set || match.peer.delay.per_seat;
	if (!reports_seat || (match.peer.delay.automatic && !match.peer.delay.applied))
		return opening;
	const u32 rollback = match.peer.delay.per_seat ? std::max(match.peer.prediction.depth_current, match.peer.prediction.depth_previous) + 1 : 0u;
	return pbd::set_delay::report(opening, match.peer.delay.input_delay, rollback);
}

pbd::peer_message::input_message pbd::session_runtime::peer_session::outgoing_message(u32 boundary)
{
	pbd::peer_message::input_message m;
	m.role = match.peer.role;
	m.confirmed = match.peer.confirmation.confirmed;
	if (match.peer.confirmation.confirmed >= 0)
		m.combat = engine.rows.tick_at(match.peer.confirmation.confirmed).combat;
	// With a scheduled input delay D the owned values of ticks up to boundary + D are already fixed
	// (device reads up to boundary - 1) and are published ahead; the 16-tick window ends at the last such tick.
	append_outgoing_inputs(m, boundary);
	const u64 now_us = session_us();
	const u32 echo_held_us = match.peer.link.last_recv_send_us ? static_cast<u32>(std::min<u64>(now_us - match.peer.link.last_recv_at_us, 0xffffffffu)) : 0u;
	// This peer's boundary, the announced input delay and its smoothed advantage for time sync.
	m.sync = {.session = match.peer.session,
		.send_us = now_us,
		.echo_us = match.peer.link.last_recv_send_us,
		.echo_held_us = echo_held_us,
		.boundary = boundary,
		.delay_announce = announced_delay(),
		.advantage_milli = static_cast<s32>(std::clamp(match.peer.sync.adv_ewma, -1000.0, 1000.0) * 1000.0),
		.advantage_valid = match.peer.sync.adv_valid ? 1u : 0u};
	// The session segment this peer has entered and the one before it, so a one-boundary segment is not missed.
	const auto& segments = engine.session.segments;
	m.segment = {.number = segments.number,
		.first_index = segments.index,
		.scene = segments.scene,
		.prev_first_index = segments.prev_index,
		.prev_scene = segments.prev_scene,
		.counter = segments.counter,
		.prev_counter = segments.prev_counter,
		.rank_stakes = segments.rank_stakes,
		.prev_rank_stakes = segments.prev_rank_stakes,
		.records = segments.records,
		.prev_records = segments.prev_records,
		.look_slot = segments.look_slot,
		.prev_look_slot = segments.prev_look_slot};
	// The exit gate: the gated segment, its first ready index + 1, and the index below which this
	// peer's readiness tests are all recorded.
	m.gate = {.segment = engine.session.gate.seg, .ready = engine.session.gate.ready, .through = engine.session.gate.through};
	// The newest match start's stage digest, the newest options digest, the button map of the side this peer plays and the
	// newest segment state digest (each with its match, sequence or segment number; 0 = none yet).
	m.digests = engine.session.digests.message();
	return m;
}

void pbd::session_runtime::peer_session::send(u32 boundary)
{
#if defined(_WIN32) || defined(__linux__)
	// Local input sends a picked slot + 1, which the other PC's reader accepts up to this bound.
	static_assert(pbd::costume_select::custom_slots == pbd::peer_message::max_look_slot);
	follow_path_commands(match.peer, match.lobby.channel.get());
	const auto m = outgoing_message(boundary);
	const u64 now_us = m.sync.send_us;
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
	match.peer.link.send(std::span(authenticated).first(sent_size), match.peer.link.target.load());
	match.peer.link.sent++;
	if (const auto candidate = pbd::peer_recovery::resend_target(match.peer.link.recovery.probe(epoch),
			match.peer.link.recovery.previous(epoch, now_us), match.peer.link.path_probe_turn))
	{
		// Separate authenticated sequences let a staged route prove itself even while the old route is faster.
		const auto probe_size = match.peer.link.auth.send(std::span(message).first(size), authenticated);
		if (probe_size)
		{
			match.peer.link.send(std::span(authenticated).first(probe_size), *candidate);
			match.peer.link.sent++;
		}
	}
#endif
}

void pbd::session_runtime::follow_path_commands(peer_state& peer, const pbd::set_channel::channel* lobby)
{
#if defined(_WIN32) || defined(__linux__)
	auto& link = peer.link;
	if (!link.path_reader || !lobby || !link.auth.can_learn())
		return;
	const auto now = session_us();
	if (now < link.path_poll_us)
		return;
	link.path_poll_us = now + 8000;
	const auto& identity = lobby->identity();
	const auto epoch = link.auth.epoch();
	if (!link.recovery.matches(identity.session_id, identity.set_id, peer.session, epoch))
		link.recovery.configure({identity.session_id, identity.set_id, peer.session, epoch}, link.target.load(), now,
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
		link.target_heard_us = now;
	}
#endif
}

#if defined(_WIN32) || defined(__linux__)
std::pair<u32, u32> pbd::session_runtime::peer_session::outgoing_ticks(u32 boundary, bool fixed_ahead)
{
	const u32 newest = engine.rows.inputs.empty() ? 0 : engine.rows.extent() - 1;
	u32 last = std::min(boundary + match.peer.delay.input_delay, newest);
	// Scripted inputs have no future scene classification yet. Accept at the current boundary, then resend the frozen result.
	const bool selecting = (match.lobby.selection && match.lobby.selection->active()) || (match.lobby.select_timer && match.lobby.select_timer->selecting());
	if (!match.peer.live.enabled && (engine.session.mask_start || selecting))
		last = std::min(last, boundary);
	if (fixed_ahead)
		last = std::min(std::max(boundary, match.peer.live.assigned_through), newest);
	constexpr u32 reach = pbd::peer_message::max_inputs - 1; // from the first tick of a full message to its last
	const u32 first = last >= reach ? last - reach : 0;
	// A tick lost in all 16 datagrams would never be resent; when the other peer's confirmation stalls for 250 ms every
	// other datagram carries the 16 ticks after it.
	constexpr u64 stall_us = 250'000;
	const s64 needed = s64{match.peer.confirmation.remote_confirmed} + 1;
	const bool stalled = match.peer.confirmation.remote_confirmed_us && session_us() - match.peer.confirmation.remote_confirmed_us > stall_us;
	if (stalled && needed < s64{first} && (match.peer.confirmation.resend_toggle ^= 1))
	{
		const u32 lacking = static_cast<u32>(needed);
		return {lacking, std::min(last, lacking + reach)};
	}
	return {first, last};
}

std::optional<u16> pbd::session_runtime::peer_session::outgoing_input(u32 t, u32 boundary, bool fixed_ahead)
{
	auto& rows = engine.rows;
	// An earlier tick that never ran was passed over when both PCs moved to a common tick. It resends the value published
	// before that, or 0 if none, never a different one. The current tick may still run.
	const bool passed_over = t < engine.next_index && !rows.sample_at(t).entry_seen;
	if (engine.session.enabled && passed_over)
	{
		rows.live_fixed.claim(t) = 1;
		return rows.live_inputs.claim(t);
	}
	if (!match.peer.live.enabled)
		return scripted_local(t, boundary);
	if (t <= boundary)
		return static_cast<u16>(rows.sample_at(t).raw[match.peer.role]);
	if (!rows.live_fixed[t])
	{
		if (fixed_ahead)
			return {}; // only the phase delay fixes ticks
		// Freeze the published value; the first dispatch of tick t reuses it (live_fixed), so a re-executed earlier tick's
		// fresh device read can never change what the other peer already received.
		rows.live_inputs.claim(t) = entry_value(t, match.peer.delay.input_delay);
		rows.live_fixed.claim(t) = 1;
	}
	return rows.live_inputs[t];
}

void pbd::session_runtime::peer_session::append_outgoing_inputs(pbd::peer_message::input_message& m, u32 boundary)
{
	auto& live = match.peer.live;
	const bool fight_tape = pbd::fight_tape_enabled();
	const bool phase_delay = live.enabled && (match.peer.phase.delay_on || fight_tape);
	const bool fixed_ahead = phase_delay && live.assigned_any;
	const auto [first, last] = outgoing_ticks(boundary, fixed_ahead);
	// The messages of the session's start go out before boundary 0 has read the controller. They hold no inputs, which the
	// format permits.
	if (phase_delay && !live.assigned_any && (live.bootstrap_sample || fight_tape))
	{
		live.bootstrap_withheld++;
		return;
	}
	for (u32 t = first; t <= last && t < engine.rows.extent() && m.count < pbd::peer_message::max_inputs; t++)
	{
		const auto value = outgoing_input(t, boundary, fixed_ahead);
		if (!value)
			break;
		m.inputs[m.count++] = {t, *value};
	}
}
#endif
