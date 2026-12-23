#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/core/session/pbd_stage_sync.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace
{
	bool battle_scene(u32 scene)
	{
		return scene == 17u || scene == 16u;
	}
} // namespace

bool pbd::session_runtime::boundary::session_segment_barrier()
{
	if (engine.session.enabled && pc == pcs[0] && !engine.update_active && !engine.reexecution.active)
	{
		std::array<be_t<u32>, 2> scene_at{};
		if (vm::try_access(pbd::supported_game::scene_address, scene_at.data(), sizeof(scene_at), false))
		{
			const std::array<u32, 2> now_scene{u32{scene_at[0]}, u32{scene_at[1]}};

			const bool change = engine.session.segments.last_scene_valid && now_scene[0] != engine.session.segments.last_scene[0] &&
			                    !(battle_scene(now_scene[0]) && battle_scene(engine.session.segments.last_scene[0]));
			engine.session.segments.last_scene = now_scene;
			engine.session.segments.last_scene_valid = true;
			if (change && !match.peer.enabled)
				profile_steps{engine, match, spectator}.write_custom_looks(engine.next_index, now_scene[0]);
			// A saved replay's players in the game's records, so names, ranks and PLAYER DATA show as recorded. Display
			// only; rewritten after a scrub.
			if (!match.lobby.channel && engine.direct_match.enabled() && !engine.direct_match.live_inputs())
			{
				const auto& recorded = engine.direct_match.player_names();
				const auto ranks = engine.direct_match.player_ranks();
				profile_steps{engine, match, spectator}.store_game_profiles({recorded[0], recorded[1]}, profile_steps{engine, match, spectator}.with_kept_promotions(ranks));
				profile_steps{engine, match, spectator}.store_game_records(engine.direct_match.player_records());
				if (pbd::rank_screens::configured().screens && pbd::rank_stakes::values_may_change(now_scene[0]))
					pbd::rank_screens::arm(engine.direct_match.rank_screens().value_or(pbd::rank_stakes::game_values{}), ranks);
			}
			if (change && !match.peer.enabled && (!engine.direct_match.enabled() || engine.direct_match.live_inputs()))
			{
				if (replay_segment_change(now_scene))
					return true;
			}
			if (change && match.peer.enabled)
			{
				if (peer_segment_change(now_scene))
					return true;
			}
			// Publish after the shared barrier resolved the actual picks, so the first VS frame already has their plates.
			publish_set_notices(now_scene[0]);
			publish_vs_cards(now_scene[0]);
		}
	}
	return false;
}

bool pbd::session_runtime::boundary::replay_segment_change(const std::array<u32, 2>& now_scene)
{
	// Single-instance session replay: the segment starts here, no alignment; the same menu sync as the barrier.
	const u32 k = engine.next_index;
	engine.session.segments.prev_index = engine.session.segments.index;
	engine.session.segments.prev_scene = engine.session.segments.scene;
	engine.session.segments.number++;
	engine.session.segments.index = k;
	engine.session.segments.scene = now_scene[0];
	const u32 n = engine.session.segments.number;
	if (const auto it = playback.replay.sync.find(n); it != playback.replay.sync.end())
	{
		be_t<u32> word = it->second;
		vm::try_access(pbd::supported_game::frame_counter, &word, sizeof(word), true);
	}
	if (!battle_scene(now_scene[0]) && engine.session.seed_set)
	{
		const u32 r13 = static_cast<u32>(ppu.gpr[13]);
		be_t<u32> seed_word = pbd::stage_sync::menu_seed(engine.session.seed, n);
		u8 flag = 0;
		if (vm::try_access(r13 - 0x7000, &seed_word, sizeof(seed_word), true) && vm::try_access(r13 + 0x9094, &flag, 1, true))
			engine.session.generator_syncs++;
		if (now_scene[0] == 3u && !sync_random_panel(n))
		{
			match.peer.fault = "character_rule_panel_sync";
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
	}
	if (engine.session.seed_set)
		take_segment_digest(n);
	pbd::fn_hook::draw_statistics.clear();
	pbd::fn_hook::draw_statistics_active.store(!battle_scene(now_scene[0]) ? 1u : 0u);
	pbd::fn_hook::keyed_segment.store(n);
	pbd::fn_hook::keyed_counts.clear();
	if (engine.session.gate.enabled && (now_scene[0] == 12u || now_scene[0] == 8u))
		pbd::fn_hook::gate_ready_tick.store(0);
	pbd_session_log.warning("Session (one PC): segment %u starts at boundary %u in scene %u (counter %s)", n, k, now_scene[0],
		playback.replay.sync.count(n) ? "synced from the replay file" : "not synced");
	replay_segment(k);
	return false;
}

bool pbd::session_runtime::boundary::peer_segment_change(const std::array<u32, 2>& now_scene)
{
	const u32 k = engine.next_index;
	u32 counter_now = 0;
	const u32 n = prepare_peer_segment(k, now_scene, counter_now);
	u32 target = k;
	bool held = false;
	u64 waited = 0;
	if (wait_peer_segment(n, k, target, held, waited))
		return true;
	if (target > k)
	{
		// This peer got here first: skip to the other's index. The skipped indices never run here; the laws compare with the boundary
		// that really ran last, and the game's input counter did not move with the index.
		const u32 jump = target - k;
		if (k > engine.start_index)
			engine.tick_at(target - 1) = engine.tick_at(k - 1);
		// Re-anchor the logical battle clock so the index jump advances guest time by exactly one frame.
		// A longer frame would trigger the game's CPU overload monitor and prune active effects on this peer.
		if (engine.battle_clock.enabled && engine.battle_clock.anchor_set)
			engine.battle_clock.anchor = engine.battle_clock.anchor + (static_cast<u64>(k) + 1) * engine.battle_clock.freq / 60 - (static_cast<u64>(target) + 1) * engine.battle_clock.freq / 60;
		engine.consumer_offset -= static_cast<s32>(jump);
		engine.next_index = target;
	}
	if (sync_segment_state(n, k, counter_now, now_scene))
		return true;
	// Writes names, ranks and PLAYER DATA here, where both peers are aligned and nothing earlier can be re-executed,
	// and settles the Ranked stakes.
	match.lobby.look_slots[match.peer.role] = engine.session.segments.look_slot;
	match.lobby.look_slots[1 - match.peer.role] = engine.session.segments.peer_look_slot[n % 8];
	profile_steps{engine, match, spectator}.write_game_profiles(target, now_scene[0], n);
	profile_steps{engine, match, spectator}.settle_rank_stakes(n);
	// Settle aligned peers before the configured loading scene so host loading latency does not change its executed frames.
	// PBD_SESSION_SETTLE_MS defaults to 1500; PBD_SESSION_SETTLE_SCENE defaults to 12, the last screen before battle.
	if (now_scene[0] == engine.session.gate.settle_scene && engine.session.gate.settle_ms)
	{
		if (!held)
		{
			held = true;
			vm::temporary_unlock(ppu);
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(engine.session.gate.settle_ms));
	}
	// Nothing before the segment's first boundary can be re-executed, awaited or hash-checked any more, on either peer.
	publish_through(target);
	match.peer.scan_from = std::max(match.peer.scan_from, target);
	match.peer.confirmed = std::max<s32>(match.peer.confirmed, static_cast<s32>(target) - 1);
	match.peer.hash_checked = std::max(match.peer.hash_checked, match.peer.confirmed);
	const auto text = fmt::format("{\"type\":\"session_barrier\",\"segment\":%u,\"scene\":[%u,%u],\"local_first\":%u,\"remote_first\":%u,\"aligned\":%u,\"jump\":%u,\"wait_ns\":%u}\n",
		n, now_scene[0], now_scene[1], k, engine.session.segments.peer_index[n % 8], target, target - k, waited);
	match.peer.file.write(text.data(), text.size());
	replay_segment(target);
	return false;
}

u32 pbd::session_runtime::boundary::prepare_peer_segment(u32 k, const std::array<u32, 2>& now_scene, u32& counter_now)
{
	read_word(pbd::supported_game::frame_counter, counter_now);
	engine.session.segments.prev_index = engine.session.segments.index;
	engine.session.segments.prev_scene = engine.session.segments.scene;
	engine.session.segments.prev_counter = engine.session.segments.counter;
	engine.session.segments.prev_rank_stakes = engine.session.segments.rank_stakes;
	engine.session.segments.number++;
	engine.session.segments.index = k;
	engine.session.segments.scene = now_scene[0];
	engine.session.segments.counter = counter_now;
	engine.session.segments.rank_stakes = pbd::rank_screens::configured().screens && match.lobby.rank_stakes ?
	                                          pbd::rank_stakes::stakes_word(*match.lobby.rank_stakes) :
	                                          0u;
	// The PLAYER DATA numbers this PC would write at this barrier, fixed here with the word it announces: a record that reaches
	// the set during the wait shows from the next barrier on (write_game_profiles).
	engine.session.segments.prev_records = engine.session.segments.records;
	match.lobby.records_plan = profile_steps{engine, match, spectator}.shown_game_records();
	match.lobby.ranks_plan = profile_steps{engine, match, spectator}.shown_game_ranks();
	engine.session.segments.records = pbd::game_profile::profiles_word(match.lobby.records_plan, match.lobby.ranks_plan);
	if (!match.lobby.channel && match.lobby.friend_plates)
	{
		match.lobby.friend_plan = profile_steps{engine, match, spectator}.shown_friend_plates();
		engine.session.segments.records = pbd::player_plates::word(match.lobby.friend_plan);
	}
	engine.session.segments.prev_look_slot = engine.session.segments.look_slot;
	engine.session.segments.look_slot = match.lobby.look_slot_own;
	const u32 n = engine.session.segments.number;
	if (!pbd::fn_hook::draw_statistics.empty() || pbd::fn_hook::draw_statistics_active.load())
	{
		// Draw diagnostics: the ended segment's draws per generator and caller; comparing both peers' rows finds a
		// divergent draw.
		std::string list;
		for (const auto& [key, value] : pbd::fn_hook::draw_statistics)
			fmt::append(list, "%s[%u,%u,%u,%u]", list.empty() ? "" : ",", key.first, key.second, value.first, static_cast<u32>(value.second ^ (value.second >> 32)));
		const auto text = fmt::format("{\"type\":\"draw_census\",\"segment\":%u,\"scene\":%u,\"boundary\":%u,\"draws\":[%s]}\n",
			n - 1, engine.session.segments.prev_scene, k, list);
		match.peer.file.write(text.data(), text.size());
		pbd::fn_hook::draw_statistics.clear();
	}
	pbd::fn_hook::draw_statistics_active.store(now_scene[0] != 17u && now_scene[0] != 16u ? 1u : 0u);
	pbd::fn_hook::keyed_segment.store(n);
	pbd::fn_hook::keyed_counts.clear();
	// A repick's VS loader runs after its select, as in any in-game continuation: only a straight load is gated.
	if (engine.session.gate.enabled && (now_scene[0] == 12u || now_scene[0] == 8u ||
										   (now_scene[0] == 1u && match.lobby.rematch.straight_to_vs())))
	{
		// A gated screen starts: nothing of it has been tested yet (the function callback reports its first ready index from now on).
		engine.session.gate.seg = n;
		engine.session.gate.ready = 0;
		engine.session.gate.opened = false;
		engine.session.gate.waiting = false;
		pbd::fn_hook::gate_ready_tick.store(0);
	}

	return n;
}

bool pbd::session_runtime::boundary::peer_segment_ready(u32 n, u32 k, u32& target)
{
	if (engine.session.segments.peer_number[n % 8] == n)
	{
		if (engine.session.segments.peer_scene[n % 8] != engine.session.segments.scene)
		{
			match.peer.fault = "session_segment_mismatch";
			return true;
		}
		// A jump to the other PC's segment start must fit in half the history ring; a larger gap is refused here, never
		// clamped.
		if (std::uint64_t{engine.session.segments.peer_index[n % 8]} > std::uint64_t{k} + max_updates / 2)
		{
			match.peer.fault = "session_segment_index_invalid";
			return true;
		}
		// Both frame counters move one a boundary, so they are no further apart than that. The larger one goes into both games.
		if (std::uint64_t{engine.session.segments.peer_counter[n % 8]} > std::uint64_t{engine.session.segments.counter} + max_updates / 2)
		{
			match.peer.fault = "session_segment_counter_invalid";
			return true;
		}
		// A segment edge is announced from confirmed execution only, comparing only frames before the other peer's exit
		// from the previous segment.
		const u32 check_end = std::min(k, engine.session.segments.peer_index[n % 8]);
		bool mispredicted = false;
		for (u32 t = match.peer.scan_from; t < check_end && !mispredicted; t++)
		{
			if (remote_left(t))
				continue;
			// A word the remote fighter read ahead counts as the row's own does, whether or not that has arrived.
			if (peer_lookahead_wrong(t, k))
				mispredicted = true;
			else if (!peer_usable(t, k))
				continue;
			else if (engine.session.enabled && engine.neutral_at(t))
				engine.sample_at(t).raw[1 - match.peer.role] = engine.history.peer_remote_value[t];
			else
				mispredicted = engine.sample_at(t).raw[1 - match.peer.role] != engine.history.peer_remote_value[t];
		}
		if (mispredicted)
		{
			match.peer.fault = "session_barrier_after_misprediction";
			return true;
		}
		if (peer_first_unconfirmed(k) >= check_end)
		{
			target = std::max(k, engine.session.segments.peer_index[n % 8]);
			return true;
		}
	}
	return false;
}

bool pbd::session_runtime::boundary::abort_segment_wait(u32 n, u32 k, u32 target, bool emu_stopping, bool left_waiting, bool stop_seen,
	bool lobby_ended)
{
	if (emu_stopping || left_waiting || stop_seen || lobby_ended || match.peer.fault || target >= engine.extent())
	{
		if (emu_stopping)
		{
			pbd_session_log.warning("Emulation stopped at session barrier %u.", n);
			finish(emulation_stopped);
		}
		else if (left_waiting)
			leave_session_wait(k);
		else if (stop_seen)
		{
			pbd_session_log.warning("Stop seen at session barrier %u: session ended by the player.", n);
			finish(engine.session.pending_end != collecting ? engine.session.pending_end : user_stopped);
		}
		else if (lobby_ended)
			pbd_session_log.warning("Lobby set ended at session barrier %u (lobby_set_ended): the other PC is no longer awaited.", n);
		else if (match.peer.fault)
		{
			pbd_session_log.error("Guard '%s' failed at session barrier %u (boundary %u).", match.peer.fault, n, k);
			finish(guard_failed);
		}
		else
			finish(update_limit);
		engine.end_callback();
		return true;
	}
	return false;
}

bool pbd::session_runtime::boundary::wait_peer_segment(u32 n, u32 k, u32& target, bool& held, u64& waited)
{
	const auto barrier_from = session_clock::now();
	const auto pause_credit = peer_pause_credit();
	bool stop_seen = false, emu_stopping = false, lobby_ended = false;
	auto stop_read = barrier_from;
	const u32 announce = k > 0 ? k - 1 : 0;
	// Between screens (and so between games) the other PC may still be loading: "Waiting for <name>'s game to load..."
	// until it arrives, with Leave after 30 s.
	session_wait_modal waiting{session_wait_leave()};
	bool left_waiting = false;
	peer_send(announce);
	auto last_send = session_clock::now();
	for (;;)
	{
		peer_poll(announce);
		if (match.peer.fault)
			break;
		if (peer_segment_ready(n, k, target))
			break;
		if (engine.session.segments.peer_newest > n)
		{
			match.peer.fault = "session_segment_lost";
			break;
		}
		if (pbd_emulation_stopping(ppu))
		{
			emu_stopping = true;
			break;
		}
		if (!held)
		{
			held = true;
			vm::temporary_unlock(ppu);
		}
		if (waiting.poll())
		{
			left_waiting = true;
			break;
		}
		if (session_clock::now() - last_send > std::chrono::milliseconds(10))
		{
			peer_send(announce);
			last_send = session_clock::now();
		}
		if (peer_wait_expired(barrier_from, 120, pause_credit))
		{
			if (!match.peer.fault)
				match.peer.fault = "session_barrier_timeout";
			break;
		}
		if (stop_file_written(stop_read))
		{
			stop_seen = true;
			break;
		}
		// An end asked for in game (the Start + Select hold) just before this wait ends it the same way.
		if (engine.session.pending_end != collecting)
		{
			stop_seen = true;
			break;
		}
		// The lobby may end the set meanwhile, as when the other PC refused its game: that PC never reaches this barrier, and
		// without the ending this wait would last until the stop file or the barrier's timeout.
		if (lobby_wait_end())
		{
			lobby_ended = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	waiting.end();
	peer_send(announce); // the other peer may be the one waiting
	waited = std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - barrier_from).count();
	if (abort_segment_wait(n, k, target, emu_stopping, left_waiting, stop_seen, lobby_ended))
		return true;

	return false;
}

bool pbd::session_runtime::boundary::sync_segment_state(u32 n, u32 k, u32 counter_now, const std::array<u32, 2>& now_scene)
{
	// Menu sync: both peers take the larger announced counter and, entering a menu scene, the same generator state.
	{
		const u32 remote_counter = engine.session.segments.peer_counter[n % 8];
		const u32 synced = std::max(engine.session.segments.counter, remote_counter);
		be_t<u32> word = synced;
		if (synced != counter_now)
			vm::try_access(pbd::supported_game::frame_counter, &word, sizeof(word), true);
		if (!battle_scene(now_scene[0]) && engine.session.seed_set)
		{
			const u32 r13 = static_cast<u32>(ppu.gpr[13]);
			be_t<u32> seed_word = pbd::stage_sync::menu_seed(engine.session.seed, n);
			u8 flag = 0;
			if (vm::try_access(r13 - 0x7000, &seed_word, sizeof(seed_word), true) && vm::try_access(r13 + 0x9094, &flag, 1, true))
				engine.session.generator_syncs++;
			// Into character select both peers also set the random-panel characters (see session_state::random_panel_syncs).
			if (now_scene[0] == 3u)
				sync_random_panel(n);
		}
		const auto sync_text = fmt::format("{\"type\":\"session_sync\",\"segment\":%u,\"counter_local\":%u,\"counter_remote\":%u,\"counter\":%u,\"generator\":%s}\n",
			n, engine.session.segments.counter, remote_counter, synced, json_bool(!battle_scene(now_scene[0]) && engine.session.seed_set));
		match.peer.file.write(sync_text.data(), sync_text.size());
		// The segment state digest, taken after the syncs; the parser compares it with the other peer's.
		if (engine.session.seed_set)
			take_segment_digest(n);
		if (match.peer.fault)
		{
			pbd_session_log.error("Guard '%s' failed at session barrier %u (boundary %u).", match.peer.fault, n, k);
			finish(guard_failed);
			engine.end_callback();
			return true;
		}
	}

	return false;
}
