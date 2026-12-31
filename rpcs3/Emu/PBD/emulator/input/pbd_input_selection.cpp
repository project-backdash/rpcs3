#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/input/pbd_input_ring.h"

bool pbd::session_runtime::boundary::choose_inputs(u32 index, update_sample& row, session_clock::time_point start)
{
	if (!engine.update_active)
	{
		pbd::stall_metrics::boundary(index);
		pbd::stall_metrics::scope measure_entry("update_entry");
		engine.update_active = true;
		if (!engine.reexecution.active() && pbd::fight_tape_enabled())
		{
			const auto word = [](u32 address)
			{
				return pbd::guest_memory::read<u32>(address);
			};
			const auto scene = engine.session.enabled ? std::optional{engine.session.segments.last_scene[0]} : word(pbd::supported_game::scene_address);
			const auto pending = match_view.pending_phase(), ordinal = word(game_address::round_ordinal);
			pbd::observe_fight_tape(index, scene, pending, ordinal, match.peer.enabled ? match.peer.delay.input_delay : 0);
		}
		row.throw_break = {};
		if (engine.session.enabled && !engine.reexecution.active())
		{
			// The segment barrier saw this live scene. A correction keeps the live flags, since menu ticks are lockstep.
			const auto scene = engine.session.segments.last_scene[0];
			engine.rows.claim_match(index) = pbd::supported_game::battle_scene(scene);
			engine.rows.claim_neutral(index) = !engine.rows.match_at(index) && scene != pbd::supported_game::scene::character_select;
		}
		row.host_start_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(start - engine.origin).count();
		row.raw =
			engine.rows.practice_continuous ? std::array<u16, 2>{0, 0} : std::array<u16, 2>{engine.rows.input_at(index).p1, engine.rows.input_at(index).p2};
		if (spectator.frame)
			row.raw = spectator.frame->pads;
		if (choose_direct_input(index, row))
			return true;
		choose_practice_input(index, row);
		diagnostic_hooks::choose_script_input(*this, index, row);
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
		if (engine.session.enabled && !engine.reexecution.active())
			scene = engine.session.segments.last_scene[0];
		else if (!pbd::guest_memory::read_word(pbd::supported_game::scene_address, scene))
		{
			pbd_session_log.error("Direct replay input owner read failed.");
			end_at_guard("direct_replay_scene_unreadable", guard_record::detail);
			engine.release_callback();
			return true;
		}
		// The recorded offset selects the words. The counter is only compared for playback diagnostics.
		if (!read_word(counter_address, counter))
		{
			counter = engine.start.input_counter + index + static_cast<u32>(engine.carried.consumer_offset);
			pbd_session_log.warning("Direct replay input counter unread at boundary %u; using the estimated count.", index);
		}
		std::optional<u16> viewer;
		if (playback.replay.controls && playback.replay.control_port && !playback.takeover.null_input && !playback.takeover.bridge.active)
		{
			const u16 pad = playback.takeover.ignore_pad_until_release ? 0 : diagnostic_hooks::scripted_fighter(engine, playback.replay.pad);
			viewer = static_cast<u16>(pad & ~(pad_bits::start | pad_bits::select));
		}
		const auto result = engine.direct_match.sample(index, scene, counter, row.raw, segment,
			match_view, playback.takeover.bridge.active, viewer);
		if (result == pbd::direct_match::sample_result::refused)
		{
			pbd_session_log.error("Direct replay input alignment refused.");
			end_at_guard("direct_replay_input_refused", guard_record::detail);
			engine.release_callback();
			return true;
		}
		if (result == pbd::direct_match::sample_result::ended)
			engine.direct_match_end_pending = true;
		if (result == pbd::direct_match::sample_result::input)
		{
			engine.session.segments.number = segment;
			pbd::fn_hook::current_segment.store(segment);
			if (viewer)
			{
				auto& word = row.raw[playback.replay.control_port - 1];
				if (playback.takeover.start == index && playback.takeover.phase == pbd::replay_takeover::phase::controlling)
				{
					playback.takeover.recorded_word = word;
					playback.takeover.first_word = *viewer;
				}
				word = *viewer;
			}
			const auto next = playback.takeover.bridge.next;
			if (playback.takeover.bridge.active && (next == pbd::replay_takeover::owner::left || next == pbd::replay_takeover::owner::right))
				row.raw[static_cast<u32>(next) - 1] = playback.takeover.first_word;
			if (playback.replay.controls)
				for (usz side = 0; side < 2; ++side)
					playback.replay.viewer_history[side].update(index, row.raw[side]);
		}
	}
	return false;
}

void pbd::session_runtime::boundary::choose_practice_input(u32 index, update_sample& row)
{
	if (practice.dummy.enabled && !engine.reexecution.active())
	{
		// The scheduler advances once per boundary; P1 keeps its live device read and P2 runs this recorded word.
		row.raw[1] = practice_steps{*this}.dummy_word(index);
		const u16 recording_word = practice_steps{*this}.port().recording_wakeup();
		if (practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::ready)
			row.raw[0] = recording_word;
		// The word's frame runs with the route its playback state now asks for; a refused route ends playback.
		practice.dummy.driver = practice_steps{*this}.native_route().route_dummy(index);
		practice_steps{*this}.native_route().getup_guard();
		if (practice.dummy.state != dummy_state::recording && practice.dummy.state != dummy_state::playing &&
			practice.dummy.state != dummy_state::ready && !practice.reactions.wakeup_control.armed &&
			!practice.reactions.throw_escape_control.owns())
			row.raw[1] = 0;
	}
}

void pbd::session_runtime::boundary::choose_peer_input(u32 index, update_sample& row)
{
	if (match.peer.enabled)
	{
		const u32 now = engine.reexecution.active() ? engine.correction.window.at() : index;
		row.raw[match.peer.role] = match.peer.live.enabled ? (match.peer.role == 0 ? engine.rows.input_at(index).p1 : engine.rows.input_at(index).p2) :
		                                                     peer().scripted_local(index, index);
		if (match.peer.live.enabled)
		{
			// The entry sample of this boundary (see peer_state::live_state), taken once, before anything uses it.
			if (!engine.reexecution.active() && !engine.rows.entry_sampled[index])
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
					pbd::stall_metrics::scope measure_filter("local_input_filter", index, 0, true, 1'000'000, pbd::stall_metrics::sampling::elapsed);
					engine.rows.entry_sample.claim(index) = peer().filter_local_sample(local_sample, index);
				}
				engine.rows.entry_sampled.claim(index) = 1;
				match.peer.file.write_line([&]
					{
						pbd::json::object_writer sample_row;
						sample_row.string("type", "sample")
							.integer("boundary", index)
							.integer("value", engine.rows.entry_sample[index])
							.boolean("read", read_ok)
							.integer("producer", producer);
						diagnostic_hooks::append_poll_ages(sample_row, match.peer.role);
						return sample_row.line();
					});
			}
			// With no input delay this boundary's sample may feed this very tick, so it is placed here before the tick
			// reads its word.
			if (!engine.reexecution.active() && match.peer.live.enabled && match.peer.delay.input_delay == 0 && !pbd::fight_tape_enabled() &&
				engine.rows.entry_sampled[index] && !engine.rows.entry_assigned[index])
				peer().assign_phase_delay(index, row, readiness().lockstep(index), match_view);
			if (!engine.reexecution.active() && !engine.rows.live_fixed[index] && pbd::fight_tape_enabled())
				if (const auto scripted = pbd::fight_tape_at(match.peer.role, index))
				{
					engine.rows.live_inputs.claim(index) = peer().filter_local_sample(
						static_cast<u16>((u16{scripted->sample.digital1} << 8) | scripted->sample.digital2), index);
					engine.rows.live_fixed.claim(index) = 1;
				}
			if (!engine.reexecution.active() && !engine.rows.live_fixed[index])
			{
				// With a scheduled input delay D the owned input of tick t is the entry sample of boundary t-D.
				engine.rows.live_inputs.claim(index) = peer().entry_value(index, match.peer.delay.input_delay);
				engine.rows.live_fixed.claim(index) = 1;
			}
			row.raw[match.peer.role] = engine.rows.live_inputs[index];
		}
		row.raw[1 - match.peer.role] = readiness().remote_row_word(index, now);
	}
}
