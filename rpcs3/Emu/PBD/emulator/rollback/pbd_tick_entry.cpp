#include "stdafx.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/rollback/pbd_match_observation.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/peer/pbd_state_comparison.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace
{
	// A scene pair accepted at a boundary: the start state's battle scene always, the later declared pairs under the lifecycle.
	bool scene_allowed(const pbd::session_runtime::initial_state_expectations& state, u32 a, u32 b, bool lifecycle) noexcept
	{
		const auto& scenes = state.scenes;
		for (usz i = 0; i < scenes.size(); i++)
			if (scenes[i].first == a && scenes[i].second == b)
				return i == 0 || lifecycle;
		return false;
	}

	// The guard to end with when the game's code around the reads of the battle clock is not the code it was made for.
	const char* clock_code_refusal()
	{
		constexpr u32 frame_clock = pbd::supported_game::frame_start_clock, gpu_probe = pbd::supported_game::gpu_load_probe;
		static constexpr pbd::code_digest::site<4> frame_start{{frame_clock, frame_clock + 4, frame_clock + 8, frame_clock + 12},
			pbd::code_digest::parse("3bb08d2689f032dcc44c8539009f70e33ae346d736c1cf51f0a64d53797c8653")};
		static constexpr pbd::code_digest::site<4> gpu_load{{gpu_probe - 4, gpu_probe, gpu_probe + 4, gpu_probe + 8},
			pbd::code_digest::parse("ca2f8a72569c5fe91a4d1be6fafdd47ba315eca9527585ed2f6483d948b5b9b2")};
		if (!pbd::guest_code::matches(frame_start))
			return "battle_clock_frame_start_site_mismatch";
		return pbd::guest_code::matches(gpu_load) ? nullptr : "battle_clock_gpu_load_site_mismatch";
	}
} // namespace

bool pbd::session_runtime::tick_dispatch::prepare_battle_clock()
{
	auto& clock = engine.battle_clock;
	if (!clock.enabled())
		return false;
	const char* refusal = nullptr;
	if (!clock.take_anchor())
		refusal = "battle_clock_anchor_unavailable";
	else if (clock.needs_code_check())
	{
		refusal = clock_code_refusal();
		if (!refusal)
			clock.code_checked();
	}
	if (!refusal && clock.read_before_anchor())
		refusal = "battle_clock_read_before_anchor";
	if (refusal)
		fail(refusal);
	return refusal != nullptr;
}

bool pbd::session_runtime::tick_dispatch::adapt_frame_clock()
{
	const bool replaying = engine.correction.enabled && engine.correction.window.open() && engine.battle_clock.running();
	if (!replaying || engine.battle_clock.write_frame_start(index))
		return false;
	fail("correction_frame_start_write_failed");
	return true;
}

bool pbd::session_runtime::tick_dispatch::read_boundary_input(bool soft_mode, bool& round_reset)
{
	row.entry_r1 = ppu.gpr[1];
	const u32 expected_counter = engine.start.input_counter + index + static_cast<u32>(engine.carried.consumer_offset);
	row.before_read = read_word(counter_address, row.before_counter);
	if (!row.before_read)
	{
		// Presentation and recording still need a number. It is an estimate, never evidence of a reset or a missed input.
		row.before_counter = expected_counter;
		row.counter_gap = engine.carried.consumer_unread = true;
		pbd_session_log.warning("Input counter unread at boundary %u on entry.", index);
	}
	else if (std::exchange(engine.carried.consumer_unread, false))
		engine.carried.consumer_offset = pbd::session_start::counter_offset(row.before_counter, engine.start.input_counter, index);
	else if (row.before_counter != expected_counter)
	{
		if (engine.round_lifecycle && row.before_counter == 0 && index > 0)
		{
			// The game starts its input counter again at a phase change (K.O., round end, round start). The index, which
			// both PCs share, goes on; only the counter that is expected here changes.
			engine.carried.consumer_offset = pbd::session_start::counter_offset(0, engine.start.input_counter, index);
			round_reset = true;
		}
		else if (engine.session.enabled && index > 0 && !engine.rows.match_at(index))
		{
			// In a menu the counter also starts again at a screen change, and not always at 0.
			engine.carried.consumer_offset = pbd::session_start::counter_offset(row.before_counter, engine.start.input_counter, index);
			round_reset = true;
		}
		else if (engine.direct_match.enabled() || spectator.channel || (soft_mode && index > 0) ||
				 (match.peer.enabled && (engine.session.enabled || index > 0)))
		{
			// The counter was set back or jumped between two boundaries (round end, cut-scene).
			engine.carried.consumer_offset =
				pbd::session_start::counter_offset(row.before_counter, engine.start.input_counter, index);
			round_reset = true;
			if (!spectator.channel)
				soft_fail("entry_consumer_mismatch");
			else
				pbd_session_log.warning("Spectator: input counter changed at boundary %u to %u.", index, row.before_counter);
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
		row.start_phase.verified = scene_read && match_view.read_pending_phase(row.start_phase.pending);
	}
	if (!scene_read || (!engine.session.enabled && !scene_allowed(engine.start, scene_now[0],
													   scene_now[1], engine.round_lifecycle)))
	{
		if (scene_read && match.peer.enabled && engine.round_lifecycle && index > 0)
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
	if (engine.direct_match.enabled() && !engine.reexecution.active())
	{
		// Keep the ordinary native end/score observation, then stop before any menu input executes.
		if (engine.direct_match_end_pending)
		{
			finish(match_ended);
			return true;
		}
		// The direct resource initializer runs guest code only on entry zero.
		if (!index)
			match_view = {};
		if (!engine.direct_match.start(ppu, index))
		{
			end_at_guard("direct_replay_start_refused", guard_record::detail);
			return true;
		}
	}
	if (match.lobby.rematch.active() && !engine.reexecution.active())
	{
		// A rematch can run the game's initializer before the observers below.
		match_view = {};
		const auto loaded = match.lobby.rematch.advance(ppu, index);
		if (loaded.state == pbd::rematch::progress::refused)
		{
			pbd_session_log.error("Lobby Rematch failed: %s (CPU flags %x, scheduler preemption %u, current function %u)",
				loaded.reason, static_cast<u32>(ppu.state.load()), ppu.ack_suspend ? 1u : 0u, ppu.current_function ? 1u : 0u);
			if (match.lobby.set)
				match.lobby.set->refuse(loaded.reason, "The next game could not load.");
			end_at_guard("lobby_rematch_load_failed", guard_record::detail);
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
		const auto& tick = engine.rows.tick_at(index);
		if (!engine.direct_match.verify_sync(index, engine.session.segments.number, tick.scene[0], tick.frame_counter.value_or(0),
				hash_mask(engine.rows, engine.session, index), tick.combat, tick.read && tick.frame_counter.has_value(),
				[this]
				{
					row.failure = "direct_replay_peer_sync_mismatch";
					end_at_guard(row.failure);
				}))
		{
#ifdef PBD_DIAGNOSTIC_BUILD
			const auto& ranges = engine.diagnostic.match_snapshot_ranges;
			if (!ranges.empty() && !engine.checkpoint.pages.empty())
				pbd::try_optional([&]
					{
						write_memdump(engine.checkpoint.capture_directory / fmt::format("memdump-refused-%u", index), &ranges);
					});
#endif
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
		const auto& tick = engine.rows.tick_at(index);
		if (!tick.read || !tick.frame_counter)
		{
			fail("sync_frame_counter_read_failed");
			return true;
		}
		if (!spectator.channel->verify_state(index, engine.session.segments.number, tick.scene[0], *tick.frame_counter, hash_mask(engine.rows, engine.session, index), tick.combat))
		{
			fail("spectator_peer_sync_hash_mismatch");
			return true;
		}
		// The first difference a watch from a later game's start plays on through, as a saved replay notes it.
		if (const auto region = spectator.channel->take_hash_difference())
			pbd_session_log.notice("sync_hash_differs: game %u boundary %u {\"inputOffset\":%u,\"region\":%u}",
				spectator.channel->game(), index, spectator.channel->consumed(), *region);
		if (pbd::supported_game::battle_scene(tick.scene[0]) && spectator.channel->awaiting_intro())
		{
			u32 pending = 0, stage = 0, left = 0, right = 0, rounds = 0;
			const bool read = match_view.read_pending_phase(pending) && read_word(pbd::supported_game::stage_address, stage) &&
			                  read_word(game_address::selected_rows[0], left) && read_word(game_address::selected_rows[1], right) &&
			                  read_word(game_address::rounds_to_win, rounds);
			const auto phase = pbd::match_recording::classify(tick.scene[0], pending, false);
			const bool any_intro = phase.value == pbd::match_recording::phase::character_intro || phase.value == pbd::match_recording::phase::round_intro;
			const bool round_call = pending == pbd::supported_game::battle_phase::round_call;
			const bool intro = phase.verified && (spectator.channel->needs_round_state() ? round_call : any_intro);
			if (intro && read)
			{
				pbd::spectator::native_round native_round;
				if (spectator.channel->needs_round_state())
				{
					if (spectator_boundary_steps{watcher(), *spectator.channel}.wait_round())
						return true;
					if (!read_round_identity(native_round.ordinal, native_round.random))
					{
						fail("spectator_round_unreadable");
						return true;
					}
					native_round.pending_phase = pending;
				}
				if (!spectator.channel->expose(ppu.id, index, stage, left, right, rounds, true,
						spectator.channel->needs_round_state() ? &native_round : nullptr))
				{
					fail("spectator_intro_unverified");
					return true;
				}
			}
		}
	}
	return false;
}
