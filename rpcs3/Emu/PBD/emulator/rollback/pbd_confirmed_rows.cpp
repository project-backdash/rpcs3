// Confirmed rows on their way out: the match recording's events and segments, the lobby and the trace. The combat bytes
// around a mismatch are written here too.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

pbd::lobby_set::sync_facts pbd::session_runtime::sync_facts_at(const tick_rows& rows, u32 menu_hash_mask, u32 boundary)
{
	const auto& tick = rows.tick_at(boundary);
	return {boundary, tick.session_segment, tick.frame_counter, tick.scene[0], rows.match_at(boundary) ? 7u : menu_hash_mask,
		tick.gate_hold, tick.combat, tick.read};
}

void pbd::session_runtime::confirmed_rows::replay_refuse(u32 boundary, const char* reason)
{
	if (!recording.requested || recording.refused)
		return;
	recording.refused = true;
	pbd_session_log.warning("Match replay withheld at boundary %u: %s", boundary, reason);
	if (match.peer.file)
	{
		const auto text = pbd::json::object_writer{}
		                      .string("type", "replay_refused")
		                      .integer("match", 1)
		                      .integer("boundary", boundary)
		                      .string("reason", reason)
		                      .line();
		match.peer.file.write(text.data(), text.size());
	}
}

void pbd::session_runtime::confirmed_rows::replay_events(const pbd::match_recording::events& rows)
{
	using namespace pbd::match_recording;
	if (rows.refused != refusal::none)
	{
		const auto reason = fmt::format("native_lifecycle_%u", static_cast<u32>(rows.refused));
		replay_refuse(engine.next_index, reason.c_str());
		return;
	}
	// The recording needs every round's own end. The match itself does not.
	if (recording.lifecycle.round_lost())
		replay_refuse(engine.next_index, "native_round_result_unread");
	for (u32 i = 0; i < rows.count; ++i)
	{
		const auto& row = rows.values[i];
		std::string text;
		switch (row.type)
		{
		case kind::clean_start:
			text = pbd::json::object_writer{}
			           .string("type", "replay_clean_start")
			           .integer("match", row.match)
			           .integer("boundary", row.boundary)
			           .integer("counter", row.counter)
			           .boolean("clean_loaded", true)
			           .integer("seed", engine.session.seed)
			           .string("recipe_sha256", recording.recipe_sha256)
			           .string("title_id", pbd::supported_game::title_id)
			           .boolean("stage_sync", recording.stage_sync)
			           .line();
			break;
		case kind::vs:
		case kind::intro:
			text = pbd::json::object_writer{}
			           .string("type", "replay_presentation")
			           .integer("match", row.match)
			           .integer("boundary", row.boundary)
			           .string("phase", row.type == kind::vs ? "vs" : "intro")
			           .line();
			break;
		case kind::round_start:
		case kind::round_fight:
		case kind::round_end:
			text = pbd::json::object_writer{}
			           .string("type", row.type == kind::round_start ? "replay_round_start" : row.type == kind::round_fight ? "replay_round_fight" :
																															  "replay_round_end")
			           .integer("match", row.match)
			           .integer("round", row.round)
			           .integer("boundary", row.boundary)
			           .line();
			break;
		case kind::match_end:
			text = pbd::json::object_writer{}
			           .string("type", "replay_match_end")
			           .integer("match", row.match)
			           .integer("boundary", row.boundary)
			           .integer("score_left", row.score_left)
			           .integer("score_right", row.score_right)
			           .value("winner", row.outcome == winner::left ? "\"left\"" : row.outcome == winner::right ? "\"right\"" :
																												  "null")
			           .string("end_reason", "completed")
			           .line();
			break;
		}
		if (!text.empty() && (!match.peer.file || match.peer.file.write(text.data(), text.size()) != text.size()))
		{
			replay_refuse(row.boundary, "marker_write_failed");
			return;
		}
	}
}

void pbd::session_runtime::confirmed_rows::replay_segment(u32 boundary)
{
	if (!recording.requested || recording.refused || !recording.lifecycle.active())
		return;
	// The exit barrier is the exclusive match end, so it cannot open an empty segment of this replay.
	if (engine.session.in_match)
		return;
	u32 counter = 0;
	if (!read_word(pbd::supported_game::frame_counter, counter) || recording.segment >= 255)
	{
		replay_refuse(boundary, "segment_metadata_invalid");
		return;
	}
	const auto text = pbd::json::object_writer{}
	                      .string("type", "replay_segment")
	                      .integer("match", 1)
	                      .integer("segment", ++recording.segment)
	                      .integer("boundary", boundary)
	                      .integer("counter", counter)
	                      .line();
	if (!match.peer.file || match.peer.file.write(text.data(), text.size()) != text.size())
		replay_refuse(boundary, "marker_write_failed");
}

void pbd::session_runtime::confirmed_rows::replay_publish(u32 through)
{
	if (!recording.requested || recording.refused || !recording.lifecycle.active())
		return;
	const u32 stop = recording.end_pending ? std::min(through, recording.end.boundary) : through;
	for (; recording.next < stop && recording.next < engine.rows.match_replay_observed.size(); ++recording.next)
	{
		const u32 next = recording.next;
		if (engine.rows.match_replay_observed[next])
			replay_events(recording.lifecycle.observe(engine.rows.match_replay_observations[next]));
		else if (engine.rows.sample_at(next).entry_seen)
			replay_refuse(next, "confirmed_phase_missing");
		// Alignment gaps never executed an input update; only observed boundaries can carry a native phase.
		if (recording.refused)
			return;
	}
	if (recording.end_pending && through >= recording.end.boundary)
	{
		replay_events(recording.lifecycle.observe(recording.end));
		recording.end_pending = false;
	}
}

void pbd::session_runtime::confirmed_rows::publish_lobby_through(u32 through)
{
	if (match.lobby.set && !match.lobby.set->publish_through(through, [&](u32 boundary)
							   {
								   return boundary < engine.rows.samples.size() && engine.rows.sample_at(boundary).entry_seen;
							   },
							   [&](u32 boundary)
							   {
								   const auto& row = engine.rows.sample_at(boundary);
								   return pbd::lobby_set::input_records{row.raw,
									   {static_cast<u16>(row.ports[0].injected_r3), static_cast<u16>(row.ports[1].injected_r3)},
									   row.completed && !row.failure && row.ports[0].injected && row.ports[0].posted && row.ports[1].injected &&
										   row.ports[1].posted,
									   engine.rows.tick_at(boundary).look_slots};
							   },
							   [&](u32 boundary)
							   {
								   return sync_facts_at(engine.rows, engine.session.menu_hash_mask, boundary);
							   }))
	{
		// Publication can reject an older confirmed sample after the current tick has completed.
		// Report that immutable sample rather than the speculative guest state at this callback.
		if (const auto rejected = match.lobby.set->last_refusal())
			pbd_session_log.warning("Lobby confirmed lifecycle refused at boundary %u: reason=%u, phase=%u, pending=%u, phase_verified=%u, result_verified=%u, "
									"score=%u/%u, outcome=%u",
				rejected->phase.boundary, static_cast<u32>(rejected->reason), static_cast<u32>(rejected->phase.native_phase), rejected->picks.pending_phase,
				rejected->phase.phase_verified, rejected->phase.result_verified, rejected->phase.score_left, rejected->phase.score_right,
				static_cast<u32>(rejected->phase.outcome));
		finish(guard_failed);
	}
	if (match.lobby.set && match.lobby.channel)
	{
		const auto& identity = match.lobby.channel->identity();
		// Scores come only from the confirmed lifecycle, under the same context lock as the health identity.
		match.peer.link.recovery.observe_progress(identity.session_id, identity.set_id, match.peer.session, match.peer.link.auth.epoch(),
			match.lobby.set->confirmed_progress());
	}
}

void pbd::session_runtime::confirmed_rows::publish_through(u32 through)
{
	pbd::stall_metrics::scope measure_publish("confirmed_publication", through, 0, true, 200'000);
	const u32 before = engine.rows.published.load(std::memory_order_acquire);
	if (through <= before)
	{
		// A scene change may have published the match's last input already. The set still has to see the end.
		publish_lobby_through(through);
		return;
	}
	if (engine.rows.practice_continuous)
		for (u32 index = before; index < through; ++index)
		{
			if (!engine.rows.contains(index))
			{
				finish(output_failed);
				return;
			}
			const auto& row = engine.rows.sample_at(index);
			engine.rows.practice_produced.completed += row.completed;
			engine.rows.practice_produced.injected += u32{row.ports[0].injected} + u32{row.ports[1].injected};
		}
	// Marker observations from a predicted update are replaced by its corrected pass before this confirmed prefix advances.
	replay_publish(through);
	if (recording.live.enabled() || engine.session.start_skip)
		for (u32 boundary = before; boundary < through; ++boundary)
		{
			if (!engine.rows.contains(boundary) && recording.live.enabled())
			{
				recording.live.abandon_game("confirmed_history_unavailable");
			}
			if (!engine.rows.contains(boundary))
				continue;
			const auto& row = engine.rows.sample_at(boundary);
			const auto& tick = engine.rows.tick_at(boundary);
			const bool executed = row.entry_seen && row.completed && !row.failure && row.ports[0].injected && row.ports[1].injected;
			if (recording.live.enabled() && row.entry_seen && !executed)
			{
				recording.live.abandon_game("confirmed_input_unavailable");
			}
			if (recording.live.enabled() && !recording.live.confirmed(boundary, tick.session_segment, row.before_counter,
												{static_cast<u16>(row.ports[0].injected_r3), static_cast<u16>(row.ports[1].injected_r3)}, tick.scene[0],
												executed, sync_facts_at(engine.rows, engine.session.menu_hash_mask, boundary)))
			{
				recording.live.abandon_game("confirmed_prefix_refused");
			}
			if (executed && engine.session.enabled && engine.session.start_skip && engine.rows.match_at(boundary))
				for (u32 port = 0; port < 2; ++port)
				{
					// Only a held Start makes a decision; every other confirmed boundary leaves here.
					if (!(row.raw[port] & pbd::pad_bits::start))
						continue;
					const auto text = pbd::session_start::describe({boundary, port, row.raw[port], row.ports[port].injected_r3,
						row.start_phase, row.before_counter, row.after_counter, tick.round_reset});
					if (text.empty())
						continue;
					const bool masked = !(row.ports[port].injected_r3 & pbd::pad_bits::start);
					(masked ? engine.session.start_fight_masked : engine.session.start_passed)++;
					if (match.peer.file)
						match.peer.file.write(text.data(), text.size());
				}
		}
	publish_lobby_through(through);
	if (through > engine.rows.published.load(std::memory_order_acquire))
	{
		if (engine.trace)
			for (u32 index = engine.rows.published.load(std::memory_order_relaxed); index < through; ++index)
				engine.trace->push({index, engine.rows.sample_at(index), engine.rows.tick_at(index), engine.rows.match_at(index) != 0});
		engine.rows.published.store(through, std::memory_order_release);
		if (pbd::move_observer::armed())
			pbd::move_observer::confirm(through);
	}
}

// Writes the combat memory of the failing tick and of the sixteen ticks before it.
void pbd::session_runtime::write_mismatch_bundle(combat_history& history, const std::filesystem::path& directory, s32 failing)
{
	if (!history.take_mismatch(failing))
		return;
	try
	{
		const auto path = directory / fmt::format("mismatch-%d.bin", failing);
		const auto filename = pbd::env::to_utf8(path);
		pbd::diagnostic_output out(filename, fs::rewrite);
		const bool opened = !!out;
		auto result = history.write(out, failing);
		out.close();
		// A write that stops halfway reports zero bytes, so the closed file says how much of it is there.
		if (opened)
		{
			std::error_code error;
			const auto bytes = std::filesystem::file_size(path, error);
			if (!error)
			{
				if (bytes != result.bytes && result.state == pbd::mismatch_bundle::status::complete)
					result.state = pbd::mismatch_bundle::status::partial;
				result.bytes = bytes;
			}
			else
				result.state = pbd::mismatch_bundle::status::unavailable;
		}
		if (result.state == pbd::mismatch_bundle::status::complete)
			pbd_session_log.error("Mismatch bundle written for tick %d: %u ticks of combat-region bytes (%s).", failing, result.ticks, filename);
		else
			pbd_session_log.error("Mismatch bundle %s for tick %d: %u bytes, %u complete ticks (%s).",
				pbd::mismatch_bundle::name(result.state), failing, result.bytes, result.ticks, filename);
	}
	catch (...)
	{
		pbd_session_log.error("Mismatch bundle unavailable for tick %d.", failing);
	}
}
