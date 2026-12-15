#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace
{
	constexpr std::array<u32, 5> timer_table{1800, 2400, 3600, 4800, 5940};
}

bool pbd::session_runtime::tick_dispatch::prepare_battle_clock()
{
	if (engine.battle_clock.enabled)
	{
		if (!engine.battle_clock.anchor_set && g_pbd_restored_timebase_valid)
		{
			engine.battle_clock.anchor = g_pbd_restored_timebase;
			engine.battle_clock.anchor_set = true;
		}
		if (!engine.battle_clock.anchor_set)
		{
			fail("battle_clock_anchor_unavailable");
			return true;
		}
		if (engine.battle_clock.version == 2 && !engine.battle_clock.site_checked)
		{
			static constexpr pbd::code_digest::site<4> frame_start{{0x36c4b8, 0x36c4bc, 0x36c4c0, 0x36c4c4}, pbd::code_digest::parse("3bb08d2689f032dcc44c8539009f70e33ae346d736c1cf51f0a64d53797c8653")};
			static constexpr pbd::code_digest::site<4> gpu_load{{pbd::supported_game::gpu_load_probe - 4, pbd::supported_game::gpu_load_probe,
																	pbd::supported_game::gpu_load_probe + 4, pbd::supported_game::gpu_load_probe + 8},
				pbd::code_digest::parse("ca2f8a72569c5fe91a4d1be6fafdd47ba315eca9527585ed2f6483d948b5b9b2")};
			if (!pbd::guest_code::matches(frame_start))
			{
				fail("battle_clock_frame_start_site_mismatch");
				return true;
			}
			if (!pbd::guest_code::matches(gpu_load))
			{
				fail("battle_clock_gpu_load_site_mismatch");
				return true;
			}
			engine.battle_clock.site_checked = true;
		}
		if (engine.battle_clock.early_read)
		{
			fail("battle_clock_read_before_anchor");
			return true;
		}
	}
	return false;
}

bool pbd::session_runtime::tick_dispatch::adapt_frame_clock()
{
	engine.correction.frame_start_adapted = false;
	if (engine.correction.active && engine.battle_clock.enabled && engine.correction.clock.replaying && engine.battle_clock.anchor_set)
	{
		const u64 logical = engine.battle_clock.anchor + (static_cast<u64>(index) + 1) * engine.battle_clock.freq / 60;
		if (!write_dword(game_address::frame_start_time, logical))
		{
			fail("correction_frame_start_write_failed");
			return true;
		}
		engine.correction.frame_start_adapted = true;
	}

	return false;
}

bool pbd::session_runtime::tick_dispatch::read_boundary_input(bool soft_mode, bool& round_reset)
{
	row.entry_r1 = ppu.gpr[1];
	row.before_read = read_word(counter_address, row.before_counter);
	if (!row.before_read)
	{
		fail("entry_consumer_mismatch");
		return true;
	}
	if (const u32 expected_counter = initial_state().input_counter + index + static_cast<u32>(engine.consumer_offset); row.before_counter != expected_counter)
	{
		if (engine.round_lifecycle && row.before_counter == 0 && index > engine.start_index)
		{
			// Round lifecycle: the input-side counter restarts at 0 at a phase change (K.O., round end, round start).
			// The dispatch index (network frame identity) is unaffected; only the expectation re-anchors.
			engine.consumer_offset = -static_cast<s32>(initial_state().input_counter + index);
			round_reset = true;
		}
		else if (engine.session.enabled && index > engine.start_index && !engine.match_at(index))
		{
			// Session MENU boundary: the input-side counter restarts at screen changes, not always at 0; re-anchor.
			engine.consumer_offset += static_cast<s32>(row.before_counter) - static_cast<s32>(expected_counter);
			round_reset = true;
		}
		else if (pbd::session_start::entry_counter_recovery(match.peer.enabled, soft_mode, index > engine.start_index))
		{
			// The input-side counter was reset or skipped between two dispatches (round end, cut-scene): re-anchor.
			engine.consumer_offset = pbd::session_start::counter_offset(row.before_counter, initial_state().input_counter, index);
			round_reset = true;
			soft_fail("entry_consumer_mismatch");
		}
		else
		{
			fail("entry_consumer_mismatch");
			return true;
		}
	}
	if (ppu.lr != pbd::supported_game::boundary_lr || row.entry_r1 < 0x110)
	{
		fail("entry_caller_or_stack_mismatch");
		return true;
	}

	return false;
}

bool pbd::session_runtime::tick_dispatch::verify_boundary_scene(bool scene_read, const std::array<be_t<u32>, 2>& scene_now, bool soft_mode)
{
	if (engine.session.start_skip)
	{
		row.start_phase.scene = scene_now[0];
		row.start_phase.verified = scene_read && read_word(game_address::pending_phase, row.start_phase.pending);
	}
	if (!scene_read || (!engine.session.enabled && !scene_allowed(scene_now[0], scene_now[1], engine.round_lifecycle)))
	{
		if (scene_read && match.peer.enabled && engine.round_lifecycle && index > engine.start_index)
		{
			// LAN session: the game left the battle scene (match over).
			// The session ends cleanly here; an asymmetric exit surfaces as the other peer's hold timeout.
			pbd_session_log.warning("Battle scene left at boundary %u (scene %u/%u): match ended.", index, u32{scene_now[0]}, u32{scene_now[1]});
			finish(match_ended);
			return true;
		}
		if (!soft_mode || !scene_read)
		{
			fail("entry_scene_mismatch");
			return true;
		}
		soft_fail("entry_scene_mismatch");
	}

	return false;
}

bool pbd::session_runtime::tick_dispatch::advance_native_match()
{
	if (engine.direct_match.enabled() && !engine.reexecution.active)
	{
		// Keep the ordinary native end/score observation, then stop before any menu input executes.
		if (engine.direct_match_end_pending)
		{
			finish(match_ended);
			engine.in_callback.store(false);
			return true;
		}
		if (!engine.direct_match.start(ppu, index))
		{
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
	}
	if (match.lobby.rematch.active() && !engine.reexecution.active)
	{
		const auto loaded = match.lobby.rematch.advance(ppu, index);
		if (loaded.state == pbd::rematch::progress::refused)
		{
			pbd_session_log.error("Lobby Rematch failed: %s (CPU flags %x, scheduler preemption %u, current function %u)",
				loaded.reason, static_cast<u32>(ppu.state.load()), ppu.ack_suspend ? 1u : 0u, ppu.current_function ? 1u : 0u);
			if (match.lobby.set)
				match.lobby.set->refuse(loaded.reason, "The next game could not load.");
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
		if (loaded.state == pbd::rematch::progress::complete)
			pbd::game_overlay::publish(engine.game_overlay.panel);
	}

	return false;
}

bool pbd::session_runtime::tick_dispatch::verify_direct_replay()
{
	if (engine.direct_match.enabled())
	{
		const auto& tick = engine.tick_at(index);
		if (!engine.direct_match.verify_sync(index, engine.session.segments.number, tick.scene[0], tick.frame_counter,
				hash_mask(index), tick.combat, tick.read && tick.combat_read && tick.generator_read,
				[this]
				{
					row.failure = "direct_replay_peer_sync_mismatch";
					engine.guard_failure.store(row.failure);
					finish(guard_failed);
				}))
		{
			if (engine.checkpoint.capture_tick_state)
			{
				// The game's data block at the mismatched boundary (the span PBD_SESSION_MATCH_SNAPSHOT=1 also writes), to
				// compare with the recording's match snapshot.
				const std::vector<std::pair<u64, u64>> data_block{{pbd::supported_game::data_block.begin, pbd::supported_game::data_block.end}};
				write_memdump(engine.checkpoint.capture_directory / fmt::format("memdump-refused-%u", index), &data_block);
			}
			fail("direct_replay_peer_sync_mismatch");
			return true;
		}
	}
	return false;
}

bool pbd::session_runtime::tick_dispatch::verify_spectator_replay()
{
	if (spectator.channel && (!engine.direct_match.live_inputs() || spectator.frame))
	{
		const auto& tick = engine.tick_at(index);
		// The first difference a watch from a later game's start plays on through, as a saved replay notes it.
		const auto noted = [this](u32 region)
		{
			pbd_session_log.notice("sync_hash_differs: game %u boundary %u {\"inputOffset\":%u,\"region\":%u}",
				spectator.channel->game(), index, spectator.channel->consumed(), region);
		};
		if (!tick.read || !tick.combat_read || !tick.generator_read ||
			!spectator.channel->verify_state(index, engine.session.segments.number, tick.scene[0], tick.frame_counter, hash_mask(index), tick.combat, noted))
		{
			fail("spectator_peer_sync_hash_mismatch");
			return true;
		}
		const bool battle = tick.scene[0] == 16u || tick.scene[0] == 17u;
		spectator.was_battle = spectator.was_battle || battle;
		if (battle && !spectator.intro_seen)
		{
			u32 pending = 0, stage = 0, left = 0, right = 0, rounds = 0;
			const bool read = read_word(game_address::pending_phase, pending) && read_word(pbd::supported_game::stage_address, stage) && read_word(game_address::selected_rows[0], left) &&
			                  read_word(game_address::selected_rows[1], right) && read_word(game_address::rounds_to_win, rounds);
			const auto phase = pbd::match_recording::classify(tick.scene[0], pending, false);
			const bool intro = phase.verified && (spectator.channel->needs_round_state() ? pending == 4 :
																						   (phase.value == pbd::match_recording::phase::character_intro || phase.value == pbd::match_recording::phase::round_intro));
			if (intro && read)
			{
				pbd::spectator::native_round native_round;
				if (spectator.channel->needs_round_state())
				{
					be_t<u16> random_left{}, random_right{};
					if (!read_word(game_address::round_ordinal, native_round.ordinal) || native_round.ordinal > 8 ||
						!vm::try_access(game_address::actor(0) + game_address::actor_round_random, &random_left, sizeof(random_left), false) ||
						!vm::try_access(game_address::actor(1) + game_address::actor_round_random, &random_right, sizeof(random_right), false))
					{
						fail("spectator_round_unreadable");
						return true;
					}
					native_round.pending_phase = pending;
					native_round.random = {u16{random_left}, u16{random_right}};
				}
				if (!spectator.channel->expose(ppu.id, index, stage, left, right, rounds, true,
						spectator.channel->needs_round_state() ? &native_round : nullptr))
				{
					fail("spectator_intro_unverified");
					return true;
				}
				spectator.intro_seen = true;
			}
		}
	}
	return false;
}

void pbd::session_runtime::tick_dispatch::write_boundary_snapshots()
{
	if (engine.checkpoint.capture_tick_state && !engine.reexecution.active && (std::find(engine.checkpoint.dump_indices.begin(), engine.checkpoint.dump_indices.end(), index) != engine.checkpoint.dump_indices.end() || (engine.session.dump_matches && engine.session.matches && (index == engine.session.match_start || index == engine.session.match_start + 300))))
	{
		// Diagnostic guest-memory snapshot: every mapped data page of main memory, the RSX context/IO block and
		// the stack, read through the sudo alias before this boundary dispatches. Code pages stay out (write_memdump).
		const u32 count = write_memdump(engine.checkpoint.capture_directory / fmt::format("memdump-%u", index));
		pbd_session_log.warning("Memory snapshot at boundary %u: %u pages.", index, count);
	}
	if (engine.checkpoint.capture_tick_state && engine.session.enabled && !engine.session.snapshot_ranges.empty() && engine.session.matches && index == engine.session.match_start && !engine.reexecution.active)
	{
		const u32 count = write_memdump(engine.checkpoint.capture_directory / fmt::format("match-snapshot-%u-%u", engine.session.matches, index), &engine.session.snapshot_ranges);
		pbd_session_log.warning("Match snapshot %u at boundary %u: %u pages.", engine.session.matches, index, count);
	}
	if (engine.checkpoint.capture_tick_state && engine.checkpoint.late_index && index == engine.checkpoint.late_index)
	{
		// Tick write set and owner context at a later boundary, same DRTPB001 format as the holds.
		std::vector<u8> bytes;
		const bool read_ok = read_pages(engine.checkpoint.checkpoint_pages, bytes);
		const auto stem = engine.checkpoint.capture_directory / fmt::format("tick-probe-%u-late", index);
		const auto bin_utf8 = std::filesystem::path(stem.wstring() + L".bin").u8string();
		pbd::diagnostic_output out(std::string(bin_utf8.begin(), bin_utf8.end()), fs::write_new + fs::isfile);
		const u32 count = static_cast<u32>(engine.checkpoint.checkpoint_pages.size());
		const u32 cr = ppu.cr.pack();
		const std::array<u8, 4> xer{u8{ppu.xer.so}, u8{ppu.xer.ov}, u8{ppu.xer.ca}, ppu.xer.cnt};
		const bool written = read_ok && !!out && out.write("DRTPB001", 8) == 8 && out.write(&index, 4) == 4 && out.write(&count, 4) == 4 &&
		                     out.write(engine.checkpoint.checkpoint_pages.data(), count * 4ull) == count * 4ull && out.write(bytes.data(), bytes.size()) == bytes.size() &&
		                     out.write(ppu.gpr, sizeof(ppu.gpr)) == sizeof(ppu.gpr) && out.write(ppu.fpr, sizeof(ppu.fpr)) == sizeof(ppu.fpr) &&
		                     out.write(ppu.vr, sizeof(ppu.vr)) == sizeof(ppu.vr) && out.write(&cr, 4) == 4 && out.write(&ppu.lr, 8) == 8 &&
		                     out.write(&ppu.ctr, 8) == 8 && out.write(xer.data(), 4) == 4 && out.write(&ppu.cia, 4) == 4;
		const auto meta = fmt::format(
			"{\"type\":\"probe\",\"index\":%u,\"phase\":\"late\",\"pages\":%u,\"unreadable_pages\":%u,\"capture_ns\":0,\"written\":%s,"
			"\"lwmutex\":[],\"mutex\":{\"id\":0,\"read\":false,\"owner\":0,\"waiters\":false,\"lock_count\":0},\"owner_id\":%u,\"cia\":%u}\n",
			index, count, read_ok ? 0 : 1, json_bool(written), ppu.id, ppu.cia);
		const auto json_utf8 = std::filesystem::path(stem.wstring() + L".json").u8string();
		pbd::diagnostic_output json(std::string(json_utf8.begin(), json_utf8.end()), fs::write_new + fs::isfile);
		if (json)
			json.write(meta.data(), meta.size());
	}
}

void pbd::session_runtime::tick_dispatch::record_match_options_digest()
{
	if (engine.session.digests.enabled)
	{
		// Options digest at the match start: the applied values after round init.
		u32 od = 0x811c9dc5u;
		std::string listing;
		const auto add = [&](u32 address, u32 size)
		{
			std::array<u8, 64> bytes{};
			const bool ok = address && size <= bytes.size() && vm::try_access(address, bytes.data(), size, false);
			fmt::append(listing, "%s0x%x:", listing.empty() ? "" : " ", address);
			for (u32 i = 0; i < size; i++)
			{
				const u8 b = ok ? bytes[i] : 0xee;
				od = (od ^ b) * 0x01000193u;
				fmt::append(listing, "%02x", b);
			}
		};
		add(pbd::supported_game::game_mode_address, 4);
		add(game_address::round_options, 13);
		add(game_address::rounds_option, 1);
		add(pbd::replay_memory::left_wins, 8);
		add(game_address::game_rules, 16);
		add(game_address::game_rules + 0x10, 12);
		add(game_address::pause_flag, 4);
		for (const u32 slot : {game_address::actor_pointers[0], game_address::actor_pointers[1]})
		{
			u32 player = 0;
			read_word(slot, player);
			add(player ? player + 0x6ac : 0, 8);
		}
		add(game_address::controller_mappings, 64);
		// The throw break rule's L, while some port has one: both PCs must put the same words ahead into the slots.
		if (const u32 with_rule = engine.throw_break.options_digest(od); with_rule != od)
		{
			od = with_rule;
			fmt::append(listing, " throw_break_lookahead:%u,%u%s", engine.throw_break.peer_lookahead[0], engine.throw_break.peer_lookahead[1],
				engine.throw_break.tech_rolls ? " throw_break_tech_rolls" : "");
		}
		engine.session.digests.options_seq = engine.session.matches;
		engine.session.digests.options = od;
		const u32 oslot = engine.session.matches % 8;
		const bool oknown = engine.session.digests.peer_options_seq[oslot] == engine.session.matches;
		if (oknown && engine.session.digests.peer_options[oslot] != od)
			match.peer.fault = "session_options_mismatch";
		pbd_session_log.warning("Session: options digest %08x at match %u%s (%s)", od, engine.session.matches,
			oknown ? (engine.session.digests.peer_options[oslot] == od ? ", equal to the other peer's" : ", DIFFERENT from the other peer's") : "", listing);
	}
}

void pbd::session_runtime::tick_dispatch::record_match_stage_digest()
{
	// Stage digest.
	u32 digest = 0x811c9dc5u;
	const auto mix = [&](u32 word)
	{
		for (u32 s = 0; s < 32; s += 8)
			digest = (digest ^ ((word >> s) & 0xffu)) * 0x01000193u;
	};
	mix(static_cast<u32>(pbd::fn_hook::stage_controllers.size()));
	for (const u32 controller : pbd::fn_hook::stage_controllers)
	{
		be_t<u32> word{};
		mix(vm::try_access(controller + 0x48, &word, sizeof(word), false) ? u32{word} : 0xffffffffu);
	}
	engine.session.digests.stage_count = static_cast<u32>(pbd::fn_hook::stage_controllers.size());
	pbd::fn_hook::stage_controllers.clear();
	engine.session.digests.stage = digest;
	engine.session.digests.stage_match = engine.session.matches;
	record_match_options_digest();
	const u32 slot = engine.session.matches % 8;
	const bool known = engine.session.digests.peer_stage_match[slot] == engine.session.matches;
	if (known && engine.session.digests.peer_stage[slot] != digest)
		match.peer.fault = "session_stage_mismatch";
	pbd_session_log.warning("Session: stage digest %08x over %u mob controllers (match %u)%s", digest, engine.session.digests.stage_count, engine.session.matches,
		known ? (engine.session.digests.peer_stage[slot] == digest ? ", equal to the other peer's" : ", DIFFERENT from the other peer's") : "");
	if (match.peer.enabled)
	{
		const auto text = fmt::format("{\"type\":\"session_stage_digest\",\"boundary\":%u,\"match\":%u,\"controllers\":%u,\"digest\":%u}\n",
			index, engine.session.matches, engine.session.digests.stage_count, digest);
		match.peer.file.write(text.data(), text.size());
	}
}

void pbd::session_runtime::tick_dispatch::record_match_transition(bool battle, const std::array<be_t<u32>, 2>& scene_now)
{
	u32 counter = 0;
	read_word(pbd::supported_game::frame_counter, counter);
	pbd_session_log.warning("Session: %s %u at boundary %u (scene %u/%u, frame counter %u)", battle ? "match start" : "match end",
		engine.session.matches, index, u32{scene_now[0]}, u32{scene_now[1]}, counter);
	// The stage id and each player's character-table row (character, costume variant, name index) chosen for this match.
	u32 stage_id = ~0u, p1_row = ~0u, p2_row = ~0u;
	read_word(pbd::supported_game::stage_address, stage_id);
	read_word(game_address::selected_rows[0], p1_row);
	read_word(game_address::selected_rows[1], p2_row);
	if (match.peer.live.enabled && match.peer.enabled)
	{
		if (battle)
		{
			fault_guard guard(engine.fault.lock);
			engine.foreign_writes.start();
			engine.match_summary.start(engine.session.matches, stage_id, p1_row, p2_row);
		}
		else
			finish_match_summary(engine, match, true);
	}
	if (battle)
		pbd_session_log.warning("Session: match %u picks: stage 0x%x, P1 row 0x%x, P2 row 0x%x", engine.session.matches, stage_id, p1_row, p2_row);
	if (match.peer.enabled)
	{
		const auto text = fmt::format("{\"type\":\"session_%s\",\"boundary\":%u,\"match\":%u,\"scene\":[%u,%u],\"frame_counter\":%u,\"stage\":%d,\"p1_row\":%d,\"p2_row\":%d}\n",
			battle ? "match_start" : "match_end", index, engine.session.matches, u32{scene_now[0]}, u32{scene_now[1]}, counter,
			static_cast<s32>(stage_id), static_cast<s32>(p1_row), static_cast<s32>(p2_row));
		match.peer.file.write(text.data(), text.size());
	}
}

void pbd::session_runtime::tick_dispatch::read_lobby_battle(pbd::match_recording::observation& observed, pbd::lobby_set::context& context, const std::array<be_t<u32>, 2>& scene_now)
{
	using namespace pbd::match_recording;
	match.lobby.battle_seen = true;
	u32 pending = ~0u, time_index = ~0u, timer_frames = 0;
	// Each side's two big-endian halves: its VS wins, then the applied handicap percent that feeds the stock vitality.
	std::array<be_t<u16>, 2> handicap_left{}, handicap_right{};
	context.verified = read_word(pbd::supported_game::stage_address, context.stage) && read_word(game_address::selected_rows[0], context.left_row) &&
	                   read_word(game_address::selected_rows[1], context.right_row) && read_word(game_address::rounds_to_win, context.rounds) &&
	                   read_word(game_address::round_time_index, time_index) && time_index < timer_table.size() &&
	                   read_word(game_address::round_time_frames + time_index * 4, timer_frames) && timer_frames == timer_table[time_index] &&
	                   vm::try_access(pbd::replay_memory::left_wins, handicap_left.data(), sizeof(handicap_left), false) &&
	                   vm::try_access(pbd::replay_memory::right_wins, handicap_right.data(), sizeof(handicap_right), false);
	context.handicap = {u16{handicap_left[1]}, u16{handicap_right[1]}};
	context.time_index = time_index;
	const bool pending_read = read_word(game_address::pending_phase, pending);
	context.pending_phase = pending;
	be_t<u16> random_left{}, random_right{};
	context.round_verified = pending_read && pending == 4 && read_word(game_address::round_ordinal, context.round_ordinal) &&
	                         context.round_ordinal <= 8 && vm::try_access(game_address::actor(0) + game_address::actor_round_random, &random_left, sizeof(random_left), false) &&
	                         vm::try_access(game_address::actor(1) + game_address::actor_round_random, &random_right, sizeof(random_right), false);
	if (context.round_verified)
		context.round_random = {u16{random_left}, u16{random_right}};
	const auto classified = classify(u32{scene_now[0]}, pending, match.lobby.set->round_closed(), match.lobby.set->match_decided());
	observed.native_phase = classified.value;
	observed.phase_verified = pending_read && classified.verified;
}

void pbd::session_runtime::tick_dispatch::read_match_replay_context()
{
	if (!playback.match_replay.context && !engine.reexecution.active)
	{
		u32 stage = ~0u, p1 = ~0u, p2 = ~0u, rounds = 0, time_index = ~0u, timer_frames = 0;
		const bool context_read = read_word(pbd::supported_game::stage_address, stage) && read_word(game_address::selected_rows[0], p1) && read_word(game_address::selected_rows[1], p2) &&
		                          read_word(game_address::rounds_to_win, rounds) && read_word(game_address::round_time_index, time_index) &&
		                          stage <= 255 && p1 <= 255 && p2 <= 255 && rounds == playback.match_replay.lifecycle.rounds_to_win() &&
		                          time_index < timer_table.size() && read_word(game_address::round_time_frames + 4 * time_index, timer_frames) &&
		                          timer_frames == timer_table[time_index];
		if (!context_read)
			replay_refuse(index, "native_match_context_unverified");
		else
		{
			const auto text = fmt::format("{\"type\":\"replay_match_context\",\"match\":1,\"boundary\":%u,\"p1_row\":%u,\"p2_row\":%u,\"stage\":%u,\"rounds_to_win\":%u,\"round_time\":%u}\n",
				index, p1, p2, stage, rounds, timer_frames / 60);
			if (match.peer.file.write(text.data(), text.size()) != text.size())
				replay_refuse(index, "marker_write_failed");
			else
				playback.match_replay.context = true;
		}
	}
}

void pbd::session_runtime::tick_dispatch::read_replay_score(pbd::match_recording::observation& observed)
{
	using namespace pbd::match_recording;
	u32 player_left = 0, player_right = 0;
	std::array<be_t<s16>, 2> left_result{}, right_result{};
	const bool result_read = read_word(game_address::actor_pointers[0], player_left) && read_word(game_address::actor_pointers[1], player_right) &&
	                         player_left == game_address::actor(0) && player_right == game_address::actor(1) &&
	                         vm::try_access(player_left + 0x90, left_result.data(), sizeof(left_result), false) &&
	                         vm::try_access(player_right + 0x90, right_result.data(), sizeof(right_result), false);
	observed.result_verified = result_read && s16{left_result[0]} >= 0 && s16{right_result[0]} >= 0 &&
	                           s16{left_result[0]} <= 5 && s16{right_result[0]} <= 5;
	if (observed.result_verified)
	{
		observed.score_left = static_cast<u32>(s16{left_result[0]});
		observed.score_right = static_cast<u32>(s16{right_result[0]});
	}
}
