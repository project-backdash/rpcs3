#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/rollback/pbd_match_observation.h"
#include "Emu/PBD/emulator/replay/pbd_replay_playback.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"

namespace
{
	constexpr std::array<u32, 5> timer_table{1800, 2400, 3600, 4800, 5940};

	// What the log adds when the other peer's digest was here first.
	const char* compared_text(const pbd::peer_announcements::compared_digest& digest)
	{
		return !digest.compared() ? "" : digest.differs() ? ", DIFFERENT from the other peer's" :
		                                                    ", equal to the other peer's";
	}
} // namespace

namespace pbd::session_runtime
{
	// The chosen round time: its place in the game's table and its frames there. False unless the entry is the stock one.
	static bool read_round_time(u32& index, u32& frames)
	{
		return read_word(game_address::round_time_index, index) && index < timer_table.size() &&
		       read_word(game_address::round_time_frames + index * 4, frames) && frames == timer_table[index];
	}

	// The rounds each player has won, from the game's two player records.
	void match_pass::read_score(pbd::match_recording::observation& observed) const noexcept
	{
		refresh_after_wait();
		if (!wins)
		{
			std::array<be_t<u32>, 2> players{};
			std::array<be_t<s16>, 2> left{}, right{};
			static_assert(game_address::actor_pointers[1] == game_address::actor_pointers[0] + sizeof(u32));
			if (pbd::guest_memory::read_array(game_address::actor_pointers[0], players) &&
				players[0] == game_address::actor(0) && players[1] == game_address::actor(1) &&
				pbd::guest_memory::read_array(game_address::actor(0) + actor_field::result, left) &&
				pbd::guest_memory::read_array(game_address::actor(1) + actor_field::result, right) &&
				s16{left[0]} >= 0 && s16{right[0]} >= 0 && s16{left[0]} <= 5 && s16{right[0]} <= 5)
				wins = std::array{static_cast<u32>(s16{left[0]}), static_cast<u32>(s16{right[0]})};
		}
		observed.result_verified = wins.has_value();
		if (wins)
		{
			observed.score_left = (*wins)[0];
			observed.score_right = (*wins)[1];
		}
	}

	// The end of a match by the game's winner bytes; returns them if they could be read. Bytes that name no side are a draw
	// when both players have won the rounds a match needs, and otherwise leave the result unverified.
	static std::optional<std::array<u8, 3>> read_match_end(pbd::match_recording::observation& observed, u32 rounds_to_win)
	{
		using namespace pbd::match_recording;
		std::array<u8, 3> bytes{};
		const bool read = pbd::guest_memory::access(pbd::game_profile::winner_bytes, bytes.data(), bytes.size(), false);
		const auto side = read ? pbd::rank_stakes::winner_side(bytes) : std::nullopt;
		if (side)
			observed.outcome = *side == 0 ? winner::left : winner::right;
		else if (read && observed.score_left == rounds_to_win && observed.score_right == rounds_to_win)
			observed.outcome = winner::draw;
		else
			observed.missing_winner();
		observed.native_phase = phase::match_end;
		observed.phase_verified = true;
		return read ? std::optional(bytes) : std::nullopt;
	}

	bool read_round_identity(u32& ordinal, std::array<u16, 2>& random)
	{
		be_t<u16> left{}, right{};
		if (!read_word(game_address::round_ordinal, ordinal) || ordinal > 8 ||
			!pbd::guest_memory::access(game_address::actor(0) + actor_field::round_random, &left, sizeof(left), false) ||
			!pbd::guest_memory::access(game_address::actor(1) + actor_field::round_random, &right, sizeof(right), false))
			return false;
		random = {u16{left}, u16{right}};
		return true;
	}
} // namespace pbd::session_runtime

void pbd::session_runtime::match_observation::follow_scene()
{
	if (engine.session.enabled && !engine.reexecution.active())
	{
		playback.match_replay.live.observe_boundary(index, scene_now[0]);
		// A long run without a scene is the title screen; both peers read it at the same boundaries and end here.
		if (scene_now[0] == pbd::supported_game::scene::none)
		{
			if (engine.session.scene0_since == ~0u)
				engine.session.scene0_since = index;
			else if (index - engine.session.scene0_since >= session_left_vs_boundaries && engine.session.pending_end == collecting)
			{
				engine.session.pending_end = left_vs_mode;
				pbd_session_log.warning("Scene 0 since boundary %u (%u boundaries): the game left VS mode; the session ends.", engine.session.scene0_since,
					index - engine.session.scene0_since);
				match.peer.file.write_line([&]
					{
						return pbd::json::object_writer{}
					        .string("type", "left_vs_mode")
					        .integer("boundary", index)
					        .integer("since", engine.session.scene0_since)
					        .line();
					});
			}
		}
		else
			engine.session.scene0_since = ~0u;
		// Session mode: a match starts at the first battle-scene boundary and ends when the battle scene is left.
		const bool battle = pbd::supported_game::battle_scene(scene_now[0]);
		if (battle != engine.session.in_match)
		{
			practice.change_arena();
			engine.session.in_match = battle;
			if (battle)
			{
				engine.session.matches++;
				engine.session.match_start = index;
			}
			if (!battle && playback.replay.taken && engine.session.pending_end == collecting)
			{
				// A replay whose side was taken has left its recording: it ends with the match that was played.
				engine.session.pending_end = match_ended;
				pbd_session_log.warning("Replay: match %u ended at boundary %u after a side was taken; the replay ends.", engine.session.matches, index);
			}
			if (battle)
				record_stage_digest();
			record_transition(battle);
			if (const char* refusal = engine.throw_break.match_changed(battle))
				fail(refusal);
		}
	}
}

void pbd::session_runtime::match_observation::record_transition(bool battle)
{
	const auto counter = pbd::guest_memory::read<u32>(pbd::supported_game::frame_counter);
	if (counter)
		pbd_session_log.warning("Session: %s %u at boundary %u (scene %u/%u, frame counter %u)", battle ? "match start" : "match end",
			engine.session.matches, index, u32{scene_now[0]}, u32{scene_now[1]}, *counter);
	// The stage id and each player's character-table row (character, costume variant, name index) chosen for this match.
	u32 stage_id = ~0u, p1_row = ~0u, p2_row = ~0u;
	read_word(pbd::supported_game::stage_address, stage_id);
	read_word(game_address::selected_rows[0], p1_row);
	read_word(game_address::selected_rows[1], p2_row);
	if (match.peer.live.enabled && match.peer.enabled)
	{
		if (battle)
		{
			engine.writes.start_match();
			engine.match_summary.start(engine.session.matches, stage_id, p1_row, p2_row);
		}
		else
		{
			match.peer.delay.samples.end_game();
			finish_match_summary(engine, match.peer, true);
		}
	}
	if (battle)
		pbd_session_log.warning("Session: match %u picks: stage 0x%x, P1 row 0x%x, P2 row 0x%x", engine.session.matches, stage_id, p1_row, p2_row);
	if (match.peer.enabled)
	{
		match.peer.file.write_line([&]
			{
				return pbd::json::object_writer{}
			        .string("type", battle ? "session_match_start" : "session_match_end")
			        .integer("boundary", index)
			        .integer("match", engine.session.matches)
			        .integer_array("scene", std::array{u32{scene_now[0]}, u32{scene_now[1]}})
			        .integer("frame_counter", counter)
			        .integer("stage", static_cast<s32>(stage_id))
			        .integer("p1_row", static_cast<s32>(p1_row))
			        .integer("p2_row", static_cast<s32>(p2_row))
			        .line();
			});
	}
}

void pbd::session_runtime::match_observation::record_stage_digest()
{
	pbd::fnv1a32 hash;
	bool complete = !std::exchange(pbd::fn_hook::running.controllers_incomplete, false);
	hash.add_little_endian(static_cast<u32>(pbd::fn_hook::stage_controllers.size()));
	for (const u32 controller : pbd::fn_hook::stage_controllers)
	{
		u32 word = 0;
		complete = read_word(controller + 0x48, word) && complete;
		hash.add_little_endian(word);
	}
	const u32 digest = hash.value();
	const u32 controllers = static_cast<u32>(pbd::fn_hook::stage_controllers.size());
	pbd::fn_hook::stage_controllers.clear();
	auto& digests = engine.session.digests;
	// A controller that could not be read says nothing about the two games.
	if (complete)
		digests.stage.take(engine.session.matches, digest);
	record_options_digest();
	if (const char* guard = digests.mismatch())
		match.peer.fault = guard;
	pbd_session_log.warning("Session: stage digest %08x over %u mob controllers (match %u)%s", digest, controllers, engine.session.matches,
		complete ? compared_text(digests.stage) : " (not compared: unreadable)");
	if (match.peer.enabled)
	{
		match.peer.file.write_line([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "session_stage_digest")
			        .integer("boundary", index)
			        .integer("match", engine.session.matches)
			        .integer("controllers", controllers)
			        .boolean("complete", complete)
			        .integer("digest", digest)
			        .line();
			});
	}
}

void pbd::session_runtime::match_observation::record_options_digest()
{
	// Options digest at the match start: the values that apply after round init. The digest at the session start
	// (record_start_digest) covers what the menus begin with instead: the save's options, the cursors and the handicaps, but
	// not rounds_to_win and rounds_at_most, which the game takes from the round options only at round init.
	pbd::fnv1a32 hash;
	bool complete = true;
	const auto add = [&](u32 address, u32 size)
	{
		std::array<u8, 64> bytes{};
		const bool ok = address && size <= bytes.size() && pbd::guest_memory::access(address, bytes.data(), size, false);
		complete = complete && (ok || !address); // no address: a player that is not there, the same on both PCs
		for (u32 i = 0; i < size; i++)
			hash.add_byte(ok ? bytes[i] : u8{0xee});
	};
	add(pbd::supported_game::game_mode_address, 4);
	add(game_address::round_options, 13);
	add(game_address::rounds_option, 1);
	add(pbd::replay_memory::left_wins, 8);
	add(game_address::game_rules, 28);
	add(game_address::pause_flag, 4);
	for (const u32 slot : {game_address::actor_pointers[0], game_address::actor_pointers[1]})
	{
		u32 player = 0;
		complete = read_word(slot, player) && complete;
		add(player ? player + actor_field::life : 0, 8);
	}
	add(game_address::controller_mappings, 64);
	// The throw break rule's L, while some port has one: both PCs must put the same words ahead into the slots.
	const u32 digest = engine.throw_break.options_digest(hash.value());
	auto& options = engine.session.digests.options;
	// Options that could not be read say nothing about the two games; the next match reads them again.
	if (complete)
		options.take(engine.session.matches, digest);
	pbd_session_log.warning("Session: options digest %08x at match %u%s", digest, engine.session.matches,
		complete ? compared_text(options) : " (not compared: unreadable)");
}

void pbd::session_runtime::match_pass::refresh_after_wait() const noexcept
{
	if (generation == memory_wait::generation())
		return;
	generation = memory_wait::generation();
	pending.reset();
	wins.reset();
}

std::optional<u32> pbd::session_runtime::match_pass::pending_phase() const noexcept
{
	refresh_after_wait();
	if (!pending)
		pending = pbd::guest_memory::read<u32>(game_address::pending_phase);
	return pending;
}

bool pbd::session_runtime::match_observation::observe_set()
{
	if (match.lobby.set && match.lobby.set->active())
	{
		using namespace pbd::match_recording;
		observation observed{};
		observed.boundary = index;
		pbd::lobby_set::context context;
		const bool battle = pbd::supported_game::battle_scene(scene_now[0]);
		match_view.read_score(observed);
		if (battle)
		{
			read_set_battle(observed, context);
		}
		else if (match.lobby.battle_seen)
		{
			// The lobby plays a drawn match again under its own number.
			const auto winner_read = read_match_end(observed, match.lobby.channel->identity().rounds_per_game);
			const auto winner_bytes = winner_read.value_or(std::array<u8, 3>{});
			pbd_session_log.warning("Lobby native end at boundary %u: score=%u/%u, result_verified=%u, winner_read=%u, winner=%u/%u/%u, draw=%u",
				index, observed.score_left, observed.score_right, observed.result_verified,
				winner_read.has_value(), winner_bytes[0], winner_bytes[1], winner_bytes[2], observed.outcome == winner::draw);
		}
		else
		{
			const auto classified = classify(u32{scene_now[0]}, 0, false);
			observed.native_phase = classified.value;
			observed.phase_verified = classified.verified;
		}
		// Replacement is per boundary, including reexecution. Only publish_through consumes the confirmed observation.
		fight_frame = battle && context.pending_phase == pbd::supported_game::battle_phase::fight;
		const bool recorded = match.lobby.set->record(observed, context);
		if (recorded)
			confirmed().publish_through(engine.rows.published.load(std::memory_order_acquire));
		if (!recorded || !match.lobby.set->can_continue())
		{
			pbd_session_log.warning("Lobby native lifecycle refused at boundary %u: reason=%u, phase=%u, result_verified=%u, score=%u/%u, outcome=%u",
				index, static_cast<u32>(match.lobby.set->result_refusal()), static_cast<u32>(observed.native_phase),
				observed.result_verified, observed.score_left, observed.score_right, static_cast<u32>(observed.outcome));
			end_at_guard("lobby_lifecycle_refused", guard_record::detail);
			return true;
		}
	}
	return false;
}

void pbd::session_runtime::match_observation::read_set_battle(pbd::match_recording::observation& observed, pbd::lobby_set::context& context)
{
	match.lobby.battle_seen = true;
	u32 pending = ~0u, time_index = ~0u, timer_frames = 0;
	const bool pending_read = match_view.read_pending_phase(pending);
	context.pending_phase = pending;
	if (pending_read)
		observed.battle(u32{scene_now[0]}, pending);
	if (!match.lobby.set->can_start_at(observed))
		return;
	// Each side's two big-endian halves: its VS wins, then the applied handicap percent that feeds the stock vitality.
	std::array<be_t<u16>, 2> handicap_left{}, handicap_right{};
	context.verified = read_word(pbd::supported_game::stage_address, context.stage) && read_word(game_address::selected_rows[0], context.left_row) &&
	                   read_word(game_address::selected_rows[1], context.right_row) && read_word(game_address::rounds_to_win, context.rounds) &&
	                   read_round_time(time_index, timer_frames) &&
	                   pbd::guest_memory::access(pbd::replay_memory::left_wins, handicap_left.data(), sizeof(handicap_left), false) &&
	                   pbd::guest_memory::access(pbd::replay_memory::right_wins, handicap_right.data(), sizeof(handicap_right), false);
	context.handicap = {u16{handicap_left[1]}, u16{handicap_right[1]}};
	context.time_index = time_index;
	context.round_verified =
		pending_read && pending == pbd::supported_game::battle_phase::round_call && read_round_identity(context.round_ordinal, context.round_random);
}

void pbd::session_runtime::match_observation::observe_recording()
{
	if (playback.match_replay.requested && playback.match_replay.attempted && !playback.match_replay.refused)
	{
		using namespace pbd::match_recording;
		const bool battle = pbd::supported_game::battle_scene(scene_now[0]);
		if (playback.match_replay.lifecycle.complete() && battle)
			confirmed().replay_refuse(index, "fresh_checkpoint_required");
		else if (playback.match_replay.lifecycle.active() && !playback.match_replay.end_pending)
		{
			observation observed{};
			observed.boundary = index;
			match_view.read_score(observed);
			if (battle)
			{
				playback.match_replay.battle_seen = true;
				read_recording_context();
				u32 pending = ~0u;
				if (match_view.read_pending_phase(pending))
					observed.battle(u32{scene_now[0]}, pending);
			}
			else if (playback.match_replay.battle_seen)
			{
				read_match_end(observed, playback.match_replay.lifecycle.rounds_to_win());
				playback.match_replay.end = observed;
				playback.match_replay.end_pending = true;
			}
			else
			{
				const auto classified = classify(u32{scene_now[0]}, 0, false);
				observed.native_phase = classified.value;
				observed.phase_verified = classified.verified;
			}
			if (!playback.match_replay.refused && !playback.match_replay.end_pending)
			{
				if (index >= engine.rows.match_replay_observed.size())
					confirmed().replay_refuse(index, "native_timeline_limit");
				else
				{
					// A corrected pass replaces the speculative phase/result before any marker for this update is published.
					engine.rows.match_replay_observations.claim(index) = observed;
					engine.rows.match_replay_observed.claim(index) = 1;
				}
			}
			confirmed().replay_publish(engine.rows.published.load(std::memory_order_acquire));
		}
	}
}

void pbd::session_runtime::match_observation::read_recording_context()
{
	if (!playback.match_replay.context && !engine.reexecution.active())
	{
		u32 stage = ~0u, p1 = ~0u, p2 = ~0u, rounds = 0, time_index = ~0u, timer_frames = 0;
		const bool picks_read = read_word(pbd::supported_game::stage_address, stage) && read_word(game_address::selected_rows[0], p1) &&
		                        read_word(game_address::selected_rows[1], p2) && stage <= 255 && p1 <= 255 && p2 <= 255;
		const bool rules_read = read_word(game_address::rounds_to_win, rounds) && rounds == playback.match_replay.lifecycle.rounds_to_win() &&
		                        read_round_time(time_index, timer_frames);
		if (!picks_read || !rules_read)
			confirmed().replay_refuse(index, "native_match_context_unverified");
		else
		{
			if (!match.peer.file.write_line([&]
					{
						return pbd::json::object_writer{}
				            .string("type", "replay_match_context")
				            .integer("match", 1)
				            .integer("boundary", index)
				            .integer("p1_row", p1)
				            .integer("p2_row", p2)
				            .integer("stage", stage)
				            .integer("rounds_to_win", rounds)
				            .integer("round_time", timer_frames / 60)
				            .line();
					}))
				confirmed().replay_refuse(index, "marker_write_failed");
			else
				playback.match_replay.context = true;
		}
	}
}
