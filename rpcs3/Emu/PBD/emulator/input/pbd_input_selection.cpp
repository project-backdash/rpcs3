#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

bool pbd::session_runtime::boundary::choose_inputs(u32 index, update_sample& row, session_clock::time_point start)
{
	if (!engine.update_active)
	{
		pbd::stall_metrics::boundary(index);
		pbd::stall_metrics::scope measure_entry("update_entry");
		engine.update_active = true;
		if (!engine.reexecution.active && pbd::fight_tape_enabled())
		{
			u32 scene = 0, pending = ~0u, ordinal = ~0u;
			read_word(pbd::supported_game::scene_address, scene);
			read_word(game_address::pending_phase, pending);
			read_word(game_address::round_ordinal, ordinal);
			pbd::observe_fight_tape(index, scene, pending, ordinal, match.peer.enabled ? match.peer.input_delay : 0);
		}
		row.throw_break = {};
		if (engine.session.enabled && !engine.reexecution.active)
		{
			// Session mode: this tick's phase, from the scene selectors at its first dispatch (before its inputs are chosen). A
			// re-execution keeps the live pass's flag (corrections never reach menu ticks: those are lockstep).
			std::array<be_t<u32>, 2> scene_at{};
			const bool read_ok = vm::try_access(pbd::supported_game::scene_address, scene_at.data(), sizeof(scene_at), false);
			engine.match_at(index) = read_ok && (scene_at[0] == 17u || scene_at[0] == 16u) ? 1 : 0;
			engine.neutral_at(index) = read_ok && !engine.match_at(index) && scene_at[0] != 3u ? 1 : 0;
		}
		row.host_start_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(start - engine.origin).count();
		row.raw = engine.history.practice_continuous ? std::array<u16, 2>{0, 0} : std::array<u16, 2>{engine.input_at(index).p1, engine.input_at(index).p2};
		if (spectator.frame)
			row.raw = spectator.frame->pads;
		if (choose_direct_input(index, row))
			return true;
		choose_practice_input(index, row);
		choose_session_replay_input(index, row);
		diagnostic_hooks::choose_branch(*this, row);
		// Peer: the owned port from the local input script, the other port only from the transport ledger.
		choose_peer_input(index, row);
		diagnostic_hooks::choose_prediction(*this, index, row);
	}
	return false;
}

bool pbd::session_runtime::boundary::choose_direct_input(u32 index, update_sample& row)
{
	if (engine.direct_match.enabled() && !engine.direct_match.live_inputs())
	{
		u32 scene = 0, counter = 0, segment = 0;
		if (!read_word(pbd::supported_game::scene_address, scene) || !read_word(counter_address, counter))
		{
			pbd_session_log.error("Direct replay input owner read failed.");
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
		const auto result = engine.direct_match.sample(index, scene, counter, row.raw, segment,
			playback.takeover.bridge.active);
		if (result == pbd_direct_match::sample_result::refused)
		{
			pbd_session_log.error("Direct replay input alignment refused.");
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
		if (result == pbd_direct_match::sample_result::ended)
			engine.direct_match_end_pending = true;
		if (result == pbd_direct_match::sample_result::input)
		{
			engine.session.segments.number = segment;
			pbd::fn_hook::keyed_segment.store(segment);
			if (playback.replay.controls && playback.replay.control_port && !playback.takeover.null_input && !playback.takeover.bridge.active)
			{
				const auto pad = playback.takeover.ignore_pad_until_release ? 0 :
				                 playback.replay.test.word_set              ? playback.replay.test.word :
				                                                              playback.replay.pad;
				row.raw[playback.replay.control_port - 1] = static_cast<u16>(pad & ~(session_start_bit | session_select_bit));
			}
			if (playback.replay.viewer_enabled)
				for (usz side = 0; side < 2; ++side)
					playback.replay.viewer_history[side].update(index, row.raw[side]);
		}
	}
	return false;
}

void pbd::session_runtime::boundary::choose_practice_input(u32 index, update_sample& row)
{
	if (practice.dummy.enabled && !engine.reexecution.active)
	{
		// The scheduler advances once per boundary; P1 keeps its live device read and P2 runs this recorded word.
		row.raw[1] = practice_steps{*this}.practice_dummy_word(index);
		const u16 recording_word = practice_steps{*this}.practice_recording_wakeup();
		if (practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::ready)
			row.raw[0] = recording_word;
		// The word's frame runs with the route its playback state now asks for; a refused route ends playback.
		practice.dummy.driver = practice_steps{*this}.practice_dummy_route(index);
		practice_steps{*this}.practice_getup_guard();
		if (practice.dummy.state != dummy_state::recording && practice.dummy.state != dummy_state::playing &&
			practice.dummy.state != dummy_state::ready && !practice.reactions.wakeup_control.armed &&
			!practice.reactions.throw_escape_control.owns())
			row.raw[1] = 0;
	}
}

void pbd::session_runtime::boundary::choose_session_replay_input(u32 index, update_sample& row)
{
	if (playback.replay.session_replay && !match.peer.enabled)
	{
		// Single-instance session replay: the value in force at this tick's offset in its segment.
		u32 p1 = 0, p2 = 0;
		if (const auto it = playback.replay.inputs.find(engine.session.segments.number); it != playback.replay.inputs.end() && index >= engine.session.segments.index)
		{
			const u32 offset = index - engine.session.segments.index;
			const auto& changes = it->second;
			auto at = std::upper_bound(changes.begin(), changes.end(), offset, [](u32 o, const std::array<u32, 3>& c)
				{
					return o < c[0];
				});
			if (at != changes.begin())
			{
				--at;
				p1 = (*at)[1];
				p2 = (*at)[2];
			}
		}
		if (playback.replay.control_port)
		{
			// A side this PC's controller took (replay controls): its input from the controller, without START and SELECT (the
			// replay's own buttons); the other side keeps the recording.
			if (!playback.takeover.null_input)
			{
				// Replay rows carry injected words the throw break rule reads ahead, so this mask touches only START
				// and SELECT.
				static_assert(pbd::throw_break::keeps_fight_buttons(session_start_bit | session_select_bit));
				u32 word = (playback.replay.test.word_set ? playback.replay.test.word : playback.replay.pad) & ~u32{session_start_bit | session_select_bit};
				if (playback.replay.takeover && (playback.replay.pad & session_select_bit))
					word &= ~u32{0x0040 | 0x0020}; // SELECT + CROSS / CIRCLE are the takeover's
				(playback.replay.control_port == 1 ? p1 : p2) = word;
			}
		}
		row.raw = {static_cast<u16>(p1), static_cast<u16>(p2)};
		if (playback.replay.viewer_enabled)
			for (usz side = 0; side < 2; side++)
				playback.replay.viewer_history[side].update(index, row.raw[side]);
		if (playback.replay.values.empty())
			playback.replay.values.assign(engine.extent(), 0);
		if (!engine.reexecution.active && index < playback.replay.values.size())
			playback.replay.values[index] = p1 | (p2 << 16);
	}
}

void pbd::session_runtime::boundary::choose_peer_input(u32 index, update_sample& row)
{
	if (match.peer.enabled)
	{
		const u32 now = engine.reexecution.active ? engine.correction.at : index;
		row.raw[match.peer.role] = match.peer.live.enabled ? (match.peer.role == 0 ? engine.input_at(index).p1 : engine.input_at(index).p2) : scripted_local(index, index);
		if (match.peer.live.enabled)
		{
			// The entry sample of this boundary (see peer_state::live_state), taken once, before anything uses it.
			if (!engine.reexecution.active && !engine.history.entry_sampled[index])
			{
				// The newest word of the owned port, plus a button tapped into a ring slot written since the previous sample that
				// this one would skip (read_input_ring). The sample is frozen below, so what is sent is what both games execute.
				u32 producer = 0;
				pbd::stall_metrics::scope measure_ring("local_input_ring", index, 0, true, 1'000'000, pbd::stall_metrics::sampling::elapsed);
				const auto ring_word = read_input_ring(engine.input_rings[match.peer.role & 1], match.peer.role & 1, std::nullopt, &producer);
				measure_ring.finish();
				const bool read_ok = ring_word.has_value();
				u16 local_sample = ring_word.value_or(u16{0});
				{
					pbd::stall_metrics::scope measure_admission("local_input_admission", index, 0, true, 1'000'000, pbd::stall_metrics::sampling::elapsed);
					engine.history.entry_sample[index] = filter_local_sample(local_sample, index);
				}
				engine.history.entry_sampled[index] = 1;
				auto text = fmt::format("{\"type\":\"sample\",\"boundary\":%u,\"value\":%u,\"for_tick\":%u,\"read\":%s,\"producer\":%u",
					index, engine.history.entry_sample[index], index + match.peer.input_delay, json_bool(read_ok), static_cast<u32>(producer));
				diagnostic_hooks::append_poll_ages(text, match.peer.role);
				text += "}\n";
				match.peer.file.write(text.data(), text.size());
			}
			// With no input delay this boundary's sample may feed this very tick, so it is placed here before the tick
			// reads its word.
			if (!engine.reexecution.active && match.peer.phase_delay && match.peer.input_delay == 0 && !pbd::fight_tape_enabled() &&
				engine.history.entry_sampled[index] && !engine.history.entry_assigned[index])
				tick_dispatch{*this, index, row}.assign_phase_delay(peer_lockstep(index));
			if (!engine.reexecution.active && !engine.history.live_fixed[index] && pbd::fight_tape_enabled())
				if (const auto scripted = pbd::fight_tape_at(match.peer.role, index))
				{
					engine.history.live_inputs[index] = filter_local_sample(
						static_cast<u16>((u16{scripted->sample.digital1} << 8) | scripted->sample.digital2), index);
					engine.history.live_fixed[index] = 1;
				}
			if (!engine.reexecution.active && !engine.history.live_fixed[index])
			{
				// With a scheduled input delay D the owned input of tick t is the entry sample of boundary t-D.
				engine.history.live_inputs[index] = entry_value(index, match.peer.input_delay);
				engine.history.live_fixed[index] = 1;
			}
			row.raw[match.peer.role] = engine.history.live_inputs[index];
		}
		row.raw[1 - match.peer.role] = peer_remote_for(index, now);
	}
}

bool pbd::session_runtime::boundary::update_replay_round(u32 index, bool fighting)
{
	bool round_start = false;
	const u32 recorded_round = engine.direct_match.recorded_round(index);
	if (engine.session.in_match && recorded_round)
		playback.replay.round = recorded_round;
	if (!engine.session.in_match)
		playback.replay.round = 0;
	else if (fighting && !playback.replay.was_fighting)
	{
		round_start = true;
		if (!recorded_round)
			playback.replay.round++;
		playback.replay.round_start = index;
		const u32 frame = pbd::session_runtime::match_frame(engine, index);
		playback.takeover.rounds.push_back({engine.session.matches, playback.replay.round, frame});
		if (playback.replay.viewer_enabled)
		{
			const auto found = std::find_if(playback.replay.viewer_rounds.begin(), playback.replay.viewer_rounds.end(), [&](const auto& r)
				{
					return r.match == engine.session.matches && r.round == playback.replay.round;
				});
			if (found == playback.replay.viewer_rounds.end() && playback.replay.viewer_rounds.size() < 256)
				playback.replay.viewer_rounds.push_back({engine.session.matches, playback.replay.round, frame > 320 ? frame - 320 : 0, frame, -1});
			else if (found != playback.replay.viewer_rounds.end())
				found->fight = frame;
			std::sort(playback.replay.viewer_rounds.begin(), playback.replay.viewer_rounds.end(), [](const auto& a, const auto& b)
				{
					return a.match == b.match ? a.round < b.round : a.match < b.match;
				});
		}
		const auto text = fmt::format("{\"type\":\"round\",\"match\":%u,\"round\":%u,\"match_frame\":%u,\"boundary\":%u}\n",
			engine.session.matches, playback.replay.round, frame, index);
		playback.replay.control_file.write(text.data(), text.size());
		if (playback.replay.takeover_fast && playback.takeover.phase == pbd::replay_takeover::phase::watching)
			request_takeover_capture(index);
		if (pbd::replay_viewer::round_forward_finished(playback.takeover.next_match, playback.takeover.next_round,
				engine.session.matches, engine.session.in_match, playback.replay.round, true))
		{
			playback.takeover.next_round = 0;
			end_replay_fast(engine, playback, index);
		}
	}

	return round_start;
}
