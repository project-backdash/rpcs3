#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_recorder.h"
#include "Emu/PBD/emulator/session/pbd_loader_observation.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/Cell/lv2/sys_semaphore.h"
#include "Emu/IdManager.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/session/pbd_tick_witness.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"

bool pbd::session_runtime::tick_recorder::read_counters(bool soft_mode)
{
	tick.rtt_us = match.peer.rtt.last_us;
	tick.rollback_depth = engine.correction.window.at() == index ? engine.correction.window.depth() : 0;
	tick.counted = true;
	for (u32 i = 0; i < battle_counter_addresses.size(); i++)
		tick.counted = read_word(battle_counter_addresses[i], tick.battle_counters[i]) && tick.counted;
	if (!tick.counted)
	{
		// The game runs on; only this step's count cannot be judged.
		if (!index || engine.rows.tick_at(index - 1).counted)
			pbd_session_log.warning("Session: the battle's counters could not be read at boundary %u.", index);
		return false;
	}
	// Without the round lifecycle a run stays inside one round, where the battle has used as many inputs as the game counted.
	// At the round's end the input counter starts again and the battle's goes on; PBD_ROUND_TRANSITIONS only records that.
	if (row.before_read && !engine.round_lifecycle && tick.battle_counters[battle_counter::inputs_used] != row.before_counter)
	{
		if (!soft_mode)
		{
			fail("tick_witness_counter_mismatch");
			return true;
		}
		soft_fail("tick_witness_counter_mismatch");
	}

	return false;
}

void pbd::session_runtime::tick_recorder::hash_combat(bool relaxed_scope)
{
	tick.combat_read = true;
	auto* const kept = engine.session.combat_history.claim(index);
	for (u32 region = 0; region < combat_regions.size(); region++)
	{
		std::array<u8, combat_regions[0].second> bytes{}; // The players' region is the largest.
		const auto [address, size] = combat_regions[region];
		const bool read = pbd::guest_memory::access(address, bytes.data(), size, false);
		tick.combat_read = read && tick.combat_read;
		pbd::fnv1a64 hash;
		for (u32 i = 0; i < size; i++)
			hash.add_byte(combat_pointer_excluded(region, i) ? u8{0} : bytes[i]);
		tick.combat[region] = read ? hash.value() : pbd::confirmed_hash::unread_region;
		// Outside fights region 0 carries sound and intro state a rollback cannot keep identical, so its enforced hash
		// is 0 until the fight resumes.
		if (region == 0 && relaxed_scope)
			tick.audio_bookkeeping = std::exchange(tick.combat[region], 0);
		if (kept)
			kept->keep(region, std::span(bytes).first(size));
	}
}

void pbd::session_runtime::tick_recorder::hash_generator(bool relaxed_scope)
{
	// The generator's state in this PPU thread's thread-local storage.
	namespace random_tls = pbd::supported_game::random_tls;
	tick.generator_base = static_cast<u32>(ppu.gpr[13]);
	std::array<u8, 4> seed{}; // guest byte order
	std::array<u8, random_tls::tail_bytes> tail{};
	tick.generator_read = pbd::guest_memory::access(tick.generator_base - random_tls::seed_before_r13, seed.data(), seed.size(), false) &&
	                      pbd::guest_memory::access(tick.generator_base + random_tls::flag_after_r13, tail.data(), tail.size(), false);
	tick.generator_seed = read_from_ptr<be_t<u32>>(seed);
	pbd::fnv1a64 digest;
	digest.add_bytes(seed);
	if (!relaxed_scope)
		digest.add_bytes(tail); // fight boundaries only
	tick.generator_digest = digest.value();
	if (engine.session.enabled && engine.rows.match_at(index))
	{
		// The owner's libc generator joins the enforced hash at match ticks, without the noise word after its
		// table, so a divergence is compared at the tick it happens.
		pbd::fnv1a64 enforced(0x84222325cbf29ce4ull);
		enforced.add_bytes(seed);
		enforced.add_bytes(std::span(tail).first(random_tls::state_bytes));
		if (tick.generator_read && tick.combat[1] != pbd::confirmed_hash::unread_region)
			tick.combat[1] ^= enforced.value();
		else
			tick.combat[1] = pbd::confirmed_hash::unread_region;
	}
}

void pbd::session_runtime::tick_recorder::read_clocks()
{
	tick.countdown = pbd::guest_memory::read<u16>(game_address::actor(0) + actor_field::countdown);
	tick.battle_time = engine.battle_clock.enabled() ? engine.battle_clock.time_at(index) : 0;
	tick.battle_reads = engine.battle_clock.reads();
	tick.battle_clock_version = engine.battle_clock.version();
	tick.battle_frame_samples = engine.battle_clock.frame_samples();
	tick.monitor_read = read_word(game_address::load_monitor_state, tick.monitor_state) && read_word(game_address::load_monitor_start, tick.monitor_start) &&
	                    read_word(game_address::load_monitor_end, tick.monitor_end) && read_word(game_address::load_monitor_index, tick.monitor_index) &&
	                    pbd::guest_memory::read(game_address::frame_start_time, tick.frame_start);
	tick.frame_start_adapted = engine.battle_clock.frame_start_written();
}

void pbd::session_runtime::tick_recorder::keep_transition()
{
	auto* const kept = engine.session.combat_history.find(index);
	if (!kept)
		return;
	auto& out = kept->transition;
	out.capture([](u32 address, void* dst, u32 size)
		{
			return pbd::guest_memory::access(address, dst, size, false);
		},
		kept->r0);
	out.polls = std::exchange(pbd::loader_observation::pending, {});
	if (pbd::loader_observation::next_boundary == index)
		out.valid |= 1u << 16;
	else
		out.polls = {};
	pbd::loader_observation::next_boundary = index + 1;
	out.reads = tick.battle_reads;
	out.posted = engine.pacing.posted.load(std::memory_order_relaxed);
	out.flip = pbd::frame_presentation::last_reported_flip.load(std::memory_order_relaxed);
	if (tick.monitor_read)
	{
		out.frame_start = tick.frame_start;
		out.valid |= 1u << 15;
	}
	for (usz i = 0; i < out.workers.size(); ++i)
	{
		const auto& worker = pbd::loader_observation::workers[i];
		if (worker.generation.load(std::memory_order_acquire) != engine.generation)
			continue;
		const auto last = worker.last.load(std::memory_order_acquire);
		const auto sem = idm::check<lv2_obj, lv2_sema>(static_cast<u32>(last >> 32), [](lv2_sema& object)
			{
				return +object.val;
			});
		if (sem)
			out.workers[i] = {sem.ret, static_cast<u32>(last)};
	}
}

bool pbd::session_runtime::tick_recorder::verify_phase(bool soft_mode)
{
	const u32 count_before = index ? engine.rows.tick_at(index - 1).fight_count : 0;
	if (!tick.counted)
	{
		tick.fight = false;
		tick.fight_count = count_before;
		return false;
	}
	if (index > 0 && !engine.rows.tick_at(index - 1).counted)
	{
		if (!engine.round_lifecycle)
			return false;
		u32 unread = 1;
		while (unread < index && !engine.rows.tick_at(index - 1 - unread).counted)
			++unread;
		const u32 used = tick.battle_counters[battle_counter::inputs_used];
		const auto caught = pbd::tick_witness::after_unread(used, engine.start.battle_counter, count_before, unread);
		if (!caught && !(engine.session.enabled && !engine.rows.match_at(index)))
		{
			fail("tick_witness_fight_count");
			return true;
		}
		tick.fight = caught && caught->fight;
		tick.fight_count = caught ? caught->fight_count : count_before;
		// A new match set the count back in a menu.
		if (!caught)
			engine.start.battle_counter = used - tick.fight_count;
		if (tick.fight)
			engine.carried.last_fight_index = index;
	}
	else if (index > 0)
	{
		const auto& previous = engine.rows.tick_at(index - 1);
		const auto& now = tick.battle_counters;
		const auto& before = previous.battle_counters;
		const bool step = now[battle_counter::inputs_used] == before[battle_counter::inputs_used] + 1;
		const bool one_tick = (before[battle_counter::paused] == 0 || engine.session.enabled) &&
		                      now[battle_counter::updates] == before[battle_counter::updates] + 1 && step &&
		                      now[battle_counter::round_timer] == before[battle_counter::round_timer] - 1 &&
		                      now[battle_counter::round_calls] == before[battle_counter::round_calls] + 1;
		tick.one_tick = one_tick;
		if (engine.round_lifecycle)
		{
			// The two kinds of step are in docs/pbd-session-contract.md, "One step of a session". In a step that is no fight
			// step the inputs used stand still, while the other counters may move or start again.
			tick.fight = step;
			tick.fight_count = previous.fight_count + (step ? 1 : 0);
			const bool moved = now[battle_counter::inputs_used] != before[battle_counter::inputs_used];
			// In a session a new match sets the count back in a menu, for example from 7200 to 0 before the second match. The
			// fight steps then count from the new value. During a match only a fight step may change it.
			const bool new_match = engine.session.enabled && !step && !engine.rows.match_at(index) && moved;
			if (new_match)
			{
				engine.start.battle_counter = now[battle_counter::inputs_used] - tick.fight_count;
				pbd_session_log.warning("Session: a new match set the battle's count of used inputs from %u to %u at menu boundary %u.",
					before[battle_counter::inputs_used], now[battle_counter::inputs_used], index);
			}
			if (step && !one_tick)
			{
				fail("tick_witness_not_exactly_one_tick");
				return true;
			}
			// Session mode: the pause flag may be set on non-fight boundaries (the pause menu); counted, not a failure.
			if (!step && !new_match && (moved || (now[battle_counter::paused] != 0 && !engine.session.enabled)))
			{
				fail("tick_witness_counter_moved");
				return true;
			}
			if (now[battle_counter::inputs_used] != engine.start.battle_counter + tick.fight_count)
			{
				fail("tick_witness_fight_count");
				return true;
			}
			if (step)
				engine.carried.last_fight_index = index;
		}
		else if (!one_tick)
		{
			if (!soft_mode)
			{
				fail("tick_witness_not_exactly_one_tick");
				return true;
			}
			soft_fail("tick_witness_not_exactly_one_tick");
		}
	}
	else if (engine.round_lifecycle)
	{
		tick.fight = false;
		tick.fight_count = 0;
		// The savestate is in battle, so corrections may go back to the first boundary as after a fight step.
		engine.carried.last_fight_index = index;
		if (tick.battle_counters[battle_counter::inputs_used] != engine.start.battle_counter)
		{
			fail("tick_witness_fight_count");
			return true;
		}
	}

	return false;
}
