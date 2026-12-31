#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/input/pbd_input_ring.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

using namespace pbd::session_runtime;

bool pbd::session_runtime::tick_input::read_input_counter(bool soft_mode)
{
	u32 counter = 0;
	const bool counter_read = read_word(counter_address, counter);
	if (pc == tick_complete_pc)
	{
		row.after_counter = counter_read ? std::optional{counter} : std::nullopt;
	}
	if (!counter_read)
	{
		if (!row.counter_gap)
			pbd_session_log.warning("Input counter unread at boundary %u (stage %u).", index, engine.stage);
		row.counter_gap = engine.carried.consumer_unread = true;
		return false;
	}
	const bool completed = pc == tick_complete_pc;
	if (std::exchange(engine.carried.consumer_unread, false))
	{
		// Completion has already counted this input, but a zero could be a late restart. It cannot tell us the entry value.
		engine.carried.consumer_offset = pbd::session_start::counter_offset(counter, engine.start.input_counter, index + completed);
		if (!row.before_read && !completed)
		{
			row.before_counter = counter;
			row.counter_restarted = false;
		}
		return false;
	}
	const u32 before = row.counter_gap ? engine.start.input_counter + index + static_cast<u32>(engine.carried.consumer_offset) : row.effective_counter();
	if (counter != before + completed)
	{
		// The game may also start its input counter again during a tick. The new value is taken as at the tick's start,
		// since the counter only serves as a check.
		const bool restart_after_increment = pc == tick_complete_pc && counter == 0;
		const bool late_restart = engine.round_lifecycle && (!engine.reexecution.active() || match.peer.enabled || diagnostic_hooks::ledger_delay(engine)) &&
		                          pbd::session_start::input_counter_restarted(before, counter, completed);
		if (late_restart)
		{
			row.counter_restarted = true;
			engine.carried.consumer_offset =
				pbd::session_start::counter_offset(0, engine.start.input_counter, index + restart_after_increment);
			engine.rows.claim_tick(index).round_reset = true;
			const char* wait = "no hold";
			if (match.peer.prediction.held_at == index)
				wait = "entry held for the peer";
			else if (readiness().phase_lockstep(index))
				wait = "lockstep phase";
			pbd_session_log.warning("The input counter started again inside boundary %u (stage %u); accepted (%s).", index, engine.stage, wait);
		}
		else if (spectator.channel || engine.direct_match.enabled())
			pbd_session_log.warning("Playback: input counter changed at boundary %u (stage %u) to %u.", index, engine.stage, counter);
		else if (!soft_mode && !match.peer.enabled)
		{
			fail("invocation_consumer_mismatch");
			return true;
		}
		else
		{
			// Record an online counter mismatch: no game code reads this counter, and per-tick hashes enforce state agreement.
			soft_fail("invocation_consumer_mismatch");
			if (match.peer.enabled)
				pbd_session_log.warning("Input counter %u at boundary %u (stage %u, entry %u) did not match a restart; recorded, match continues.",
					counter, index, engine.stage, row.before_counter);
		}
	}

	return false;
}

bool pbd::session_runtime::tick_input::inject_input(u32 port, port_sample& sample, u32 raw)
{
	sample.original_r3 = ppu.gpr[3];
	read_practice_input(port, sample, raw);
	// A peer session froze the claim into its own sample (filter_local_sample), so its owned port executes that value
	// unchanged, live and in every re-execution. Only Practice, whose input no other PC executes, blanks the ports here.
	if (pbd::game_overlay::blanks_executed_port(engine.game_overlay.claim, match.peer.enabled, practice.enabled))
	{
		raw = 0;
		row.raw[port] = 0;
		row.throw_break[port].practice_word = 0;
	}
	if (practice.enabled && !match.peer.enabled && practice.opening.holds_port(port))
	{
		raw = 0;
		row.raw[port] = 0;
		row.throw_break[port].practice_word = 0;
	}
	// Select confirms and suppressed start/menu words cannot move either fighter or invalidate a neutral picture.
	if (practice.enabled && !match.peer.enabled)
		pbd::custom_photo::observe_input(raw, practice.presentation().fight_live);
	// Live controller: the device read is recorded in original_r3 and becomes the NEXT tick's input;
	// this tick injects row.raw exactly like an input-script value so both peers execute identical, pre-published inputs.
	if (ppu.lr != input_load_pc || ppu.gpr[21] != mapping_base || !mapping_matches(port))
	{
		fail("latch_return_or_mapping_mismatch");
		return true;
	}
	if (engine.session.enabled && engine.rows.match_at(index) && (raw & pbd::pad_bits::start) && !pbd::session_start::permits_skip(row.start_phase) &&
		!engine.rows.start_executed_at(index))
	{
		engine.rows.claim_start_executed(index) = 1;
		engine.session.start_in_battle_executed++;
		pbd_session_log.error("Start executed in battle at boundary %u, port %u, replay %u", index, port, engine.reexecution.active() ? 1 : 0);
	}

	// Replace the raw word; the game's instructions still convert it and update held/rising masks and the counter.
	ppu.gpr[3] = raw;
	if (spectator.channel)
		spectator.expected[port] = static_cast<u16>(raw);
	sample.injected_r3 = raw;

	return false;
}

bool pbd::session_runtime::tick_input::verify_input(u32 port, port_sample& sample, u32 raw)
{
	const auto& latched = sample.latched.emplace(latched_words{ppu.gpr[25], ppu.gpr[29], ppu.gpr[0], ppu.gpr[9]});
	sample.stored_held = pbd::guest_memory::read<u32>(game_address::held_masks + port * 4);
	sample.stored_rising = pbd::guest_memory::read<u32>(masks_address + port * 4);
	const u32 held = pbd::pad_bits::mapped_mask(raw);
	const u32 rising = held & ~engine.carried.previous_held[port];
	if (latched.raw != raw || latched.effective != raw || latched.held != held || latched.rising != rising)
	{
		fail("native_raw_held_or_rising_mismatch");
		return true;
	}
	if (sample.stored_held != held || sample.stored_rising != rising)
	{
		fail("stored_held_or_rising_mismatch");
		return true;
	}
	sample.posted = true;
	engine.carried.previous_held[port] = held;
	return false;
}

void pbd::session_runtime::tick_input::read_practice_input(u32 port, const port_sample& sample, u32& raw)
{
	if (practice.enabled && !engine.reexecution.active())
	{
		// The game's word, plus a button tapped into a ring slot written since the previous frame that this read
		// skipped (read_input_ring). The row keeps the result, so a rewind replays it unchanged.
		const auto game_word = static_cast<u16>(sample.original_r3.value_or(0));
		raw = read_input_ring(engine.input_rings[port], port, game_word).value_or(game_word);
		// The pause or resume START Practice injects into P1's word this frame, the only START the game may read in the fight.
		bool practice_press = false;
		if (practice.observed_game().pause_valid ||
			(port == 0 && engine.session.in_match && practice.observed_game().screen == screen_none))
		{
			const auto filtered = practice.filter_port({port, index, engine.session.in_match, playback.takeover.ignore_pad_until_release,
														   raw, row.raw[port], pbd_local_pad_word},
				row.throw_break[port]);
			raw = filtered.word;
			practice_press = filtered.start;
		}
		// Practice before its pause state can be read. The Settings claim needs no test, because cellPad already
		// returns neutral words while it holds this controller.
		else
		{
			raw = practice.select_word(static_cast<u16>(raw), playback.takeover.ignore_pad_until_release);
		}
		if (!practice_press && practice.observed_game().pause_valid)
		{
			const auto side = practice.sides.of(port);
			// A recorded move may drive the side while its fight runs and nothing else holds the controller.
			const bool fighting = engine.session.in_match && !practice.observed_game().paused && !practice.reset_pending();
			const bool awaiting_release = practice.dummy.ignore_until_release || playback.takeover.ignore_pad_until_release;
			const auto menu_holds = [&]
			{
				return pbd::practice::controls::claims_input(practice.pause_scene(engine.session.in_match)) || pbd::settings_menu::claimed() ||
				       engine.game_overlay.claim;
			};
			const bool allowed = side && fighting && !awaiting_release && !menu_holds();
			const auto move_word =
				pbd::practice::dummy_move::input(practice.move_bank.get(), port, allowed, side && *side == pbd::practice::movement::screen_side::right);
			if (move_word)
			{
				raw = *move_word;
				row.throw_break[port].practice_word = static_cast<u16>(raw);
			}
		}
		if (!practice_press)
			raw = pbd::practice::controls::fight_word(raw, engine.session.in_match && practice.observed_game().screen == screen_none);
		// Loading phases consume neutral input in the same way at the injection and verification stages. A live
		// device read must not replace that decision between character select and the native Practice arena.
		if (engine.session.enabled && engine.rows.neutral_at(index))
		{
			raw = 0;
			row.throw_break[port].practice_word = 0;
		}
		row.raw[port] = static_cast<u16>(raw);
	}
}
