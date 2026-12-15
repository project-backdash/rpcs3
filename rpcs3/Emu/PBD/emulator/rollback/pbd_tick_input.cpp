#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

bool pbd::session_runtime::tick_dispatch::read_input_counter(bool soft_mode)
{
	u32 counter = 0;
	const bool counter_read = read_word(counter_address, counter);
	if (pc == pcs[3])
	{
		row.after_read = counter_read;
		row.after_counter = counter;
	}
	if (!counter_read)
	{
		fail("invocation_consumer_mismatch");
		return true;
	}
	if (counter != row.before_counter + (pc == pcs[3] ? 1 : 0))
	{
		// Keyread restarts the counter asynchronously; re-anchor as at entry, since the counter is only a consistency
		// check.
		const bool restart_after_increment = pc == pcs[3] && counter == 0;
		const bool late_restart = engine.round_lifecycle && (!engine.reexecution.active || match.peer.enabled || diagnostic_hooks::ledger_delay(engine)) &&
		                          pbd::session_start::input_counter_restarted(row.before_counter, counter, pc == pcs[3]);
		if (late_restart)
		{
			row.before_counter = 0;
			engine.consumer_offset = -static_cast<s32>(initial_state().input_counter + index + (restart_after_increment ? 1 : 0));
			engine.tick_at(index).round_reset = true;
			pbd_session_log.warning("Input-side counter restart landed inside boundary %u (stage %u); accepted (%s).", index, engine.stage,
				engine.correction.peer_held_index == index ? "entry held for the peer" : phase_lockstep(index) ? "lockstep phase" :
																												 "no hold");
		}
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
				pbd_session_log.warning("Input-side counter %u at boundary %u (stage %u, entry %u) did not match a restart; recorded, match continues.",
					counter, index, engine.stage, row.before_counter);
		}
	}

	return false;
}

bool pbd::session_runtime::tick_dispatch::inject_input(u32 port, port_sample& sample, u32 raw)
{
	sample.input_read_seen = true;
	sample.original_r3 = ppu.gpr[3];
	read_practice_input(port, sample, raw);
	// A peer session froze the claim into its own sample (filter_local_sample), so its owned port executes that value
	// unchanged, live and in every re-execution. Only Practice, whose input no other PC executes, blanks the ports here.
	if (pbd::game_overlay::blanks_executed_port(engine.game_overlay.claim, match.peer.enabled, practice.rewind))
	{
		raw = 0;
		row.raw[port] = 0;
		row.throw_break[port].practice_word = 0;
	}
	if (practice.rewind && !match.peer.enabled && practice.opening.holds_port(port))
	{
		raw = 0;
		row.raw[port] = 0;
		row.throw_break[port].practice_word = 0;
	}
	// Select confirms and suppressed start/menu words cannot move either fighter or invalidate a neutral picture.
	if (practice.rewind && !match.peer.enabled)
		pbd::custom_photo::observe_input(raw, practice.presentation().fight_live);
	// Live controller: the device read is recorded in original_r3 and becomes the NEXT tick's input;
	// this tick injects row.raw exactly like an input-script value so both peers execute identical, pre-published inputs.
	if (ppu.lr != pcs[1] || ppu.gpr[21] != mapping_base || !mapping_matches(port))
	{
		fail("latch_return_or_mapping_mismatch");
		return true;
	}
	if (engine.session.enabled && engine.match_at(index) && (raw & 0x0800) && !pbd::session_start::permits_skip(row.start_phase) &&
		!engine.start_executed_at(index))
	{
		engine.start_executed_at(index) = 1;
		engine.session.start_in_battle_executed++;
		pbd_session_log.error("Start executed in battle at boundary %u, port %u, replay %u", index, port, engine.reexecution.active ? 1 : 0);
	}

	// Replace the raw word; the game's instructions still convert it and update held/rising masks and the counter.
	ppu.gpr[3] = raw;
	if (spectator.channel)
		spectator.expected[port] = static_cast<u16>(raw);
	sample.injected_r3 = raw;
	sample.injected = true;

	return false;
}

bool pbd::session_runtime::tick_dispatch::verify_input(u32 port, port_sample& sample, u32 raw)
{
	sample.post_seen = true;
	sample.raw = ppu.gpr[25];
	sample.effective = ppu.gpr[29];
	sample.held = ppu.gpr[0];
	sample.rising = ppu.gpr[9];
	sample.stored_held_read = read_word(game_address::held_masks + port * 4, sample.stored_held);
	sample.stored_rising_read = read_word(masks_address + port * 4, sample.stored_rising);
	const u32 held = mapped_mask(raw);
	const u32 rising = held & ~engine.previous_held[port];
	if (sample.raw != raw || sample.effective != raw || sample.held != held || sample.rising != rising)
	{
		fail("native_raw_held_or_rising_mismatch");
		return true;
	}
	if (!sample.stored_held_read || !sample.stored_rising_read || sample.stored_held != held || sample.stored_rising != rising)
	{
		fail("stored_held_or_rising_mismatch");
		return true;
	}
	sample.posted = true;
	engine.previous_held[port] = held;
	return false;
}

void pbd::session_runtime::tick_dispatch::read_practice_input(u32 port, const port_sample& sample, u32& raw)
{
	if (practice.rewind && !engine.reexecution.active)
	{
		// The game's word, plus a button tapped into a ring slot written since the previous frame that this read
		// skipped (read_input_ring). The row keeps the result, so a rewind replays it unchanged.
		const auto game_word = static_cast<u16>(sample.original_r3);
		raw = read_input_ring(engine.input_rings[port], port, game_word).value_or(game_word);
		// The pause or resume START Practice injects into P1's word this frame, the only START the game may read in the fight.
		bool practice_press = false;
		if (practice.native.pause_valid)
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
			raw = practice_steps{*this}.practice_select_word(static_cast<u16>(raw));
		if (!practice_press && practice.native.pause_valid)
		{
			const auto side = practice.side_of(port);
			const bool allowed = side && engine.session.in_match && !practice.native.paused &&
			                     !pbd::practice::controls::claims_input(practice.pause_scene(engine.session.in_match)) && !practice.reset_pending() &&
			                     !practice.dummy.ignore_until_release && !playback.takeover.ignore_pad_until_release &&
			                     !pbd::settings_menu::claimed() && !engine.game_overlay.claim;
			const auto lesson_word = practice.lessons.input(port, allowed, side && *side == pbd::practice::movement::screen_side::right);
			if (lesson_word)
				raw = *lesson_word;
			const auto move_word = pbd::practice::dummy_move::input(practice.move_bank.get(), port, allowed, side && *side == pbd::practice::movement::screen_side::right);
			if (move_word)
				raw = *move_word;
			if (lesson_word || move_word)
				row.throw_break[port].practice_word = static_cast<u16>(raw);
		}
		if (!practice_press)
			raw = pbd::practice::controls::fight_word(raw, engine.session.in_match && practice.native.screen == 0);
		if (practice.menu.open && raw && !practice_press)
			++practice.input_leaks;
		// Loading phases consume neutral input in the same way at the injection and verification stages. A live
		// device read must not replace that decision between character select and the native Practice arena.
		if (engine.session.enabled && engine.neutral_at(index))
		{
			raw = 0;
			row.throw_break[port].practice_word = 0;
		}
		row.raw[port] = static_cast<u16>(raw);
	}
}

// The throw break rule at its probes on the owner thread. Guest writes are logged for undo first, so a rollback
// restores them with the tick.
void pbd::rollback_session::throw_break_probe(ppu_thread& ppu, u32 pc) noexcept
{
	if (ppu.id != pbd::supported_game::main_ppu_id || !m_engine || !m_engine->active.load(std::memory_order_relaxed) || !m_engine->throw_break.on)
		return;
	namespace rule = pbd::throw_break;
	auto& state = m_engine->throw_break;
	if (!state.executing)
		return;
	const u32 tick = *state.executing;
	update_sample* const repeat = state.side_row ? diagnostic_hooks::repeat_sample(*m_engine) : nullptr;
	update_sample& row = repeat ? *repeat : m_engine->sample_at(tick);
	const u32 address = static_cast<u32>(ppu.gpr[31]);
	const auto byte = [](u32 at) -> u8
	{
		u8 value = 0;
		return vm::try_access(at, &value, 1, false) ? value : u8{0};
	};
	const auto lookahead_of = state.lookahead_of(row.throw_break);
	const auto refuse = [&](const char* reason)
	{
		m_engine->guard_failure.store(reason);
		if (m_engine->live_stats)
			pbd::live_stats::publish_guard(reason);
		pbd_session_log.error("Throw break rule refused at tick %u (pc 0x%x, actor 0x%x): %s", tick, pc, address, reason);
		finish(guard_failed);
	};
	const auto known = rule::read_actor_checked(byte, address);
	if (!known)
		return;
	const auto& fighter = *known;
	auto& record = row.throw_break[fighter.port];
	const auto spans = [&](u32 move, u32 moveset)
	{
		return state.spans.get(byte, move, moveset);
	};
	const auto write = [&](u32 at, u32 value)
	{
		pbd_tick_undo_store(ppu, at, 4);
		u8 bytes[4]{static_cast<u8>(value >> 24), static_cast<u8>(value >> 16), static_cast<u8>(value >> 8), static_cast<u8>(value)};
		return vm::try_access(at, bytes, 4, true);
	};
	// The scan sees the direction fields of the word ahead while a window reads them; the stock ones go back after it. A
	// step whose word Practice blanked built them from nothing held, as offline.
	if (pc == rule::scan_entry || pc == rule::scan_exit)
	{
		const u32 fields = address + rule::actor::direction_held;
		if (pc == rule::scan_entry)
		{
			if (!record.loaded || !record.view || record.view_written || record.blanked)
				return;
			record.stock_fields = rule::read32(byte, fields);
			if (record.stock_fields != record.view_fields && !write(fields, record.view_fields))
				return refuse("throw_break_write_failed");
			record.view_written = true;
			return;
		}
		if (!record.view_written)
			return;
		if (rule::read32(byte, fields) != record.view_fields)
			return refuse("throw_break_view_changed");
		if (record.stock_fields != record.view_fields && !write(fields, record.stock_fields))
			return refuse("throw_break_write_failed");
		record.view_written = false;
		return;
	}
	if (pc == rule::latch_entry)
	{
		rule::note_step(record, fighter, static_cast<u16>(ppu.gpr[7]));
		const rule::step_registers step{static_cast<u16>(ppu.gpr[7]), static_cast<u16>(ppu.gpr[6])};
		if (const char* refusal = rule::check_latch_entry(byte, address, tick, lookahead_of, row.throw_break, state.tech_rolls, step, spans))
		{
			pbd_session_log.error("Throw break step at tick %u: held 0x%x pressed 0x%x, +0x6c4 0x%x; loaded %u, stock 0x%x, slot 0x%x, +0x6c4 "
								  "planned 0x%x (gate %u, mask 0x%x); previous step %u stock 0x%x (gate %u, known %u)",
				tick, step.held, step.pressed, rule::read32(byte, address + rule::actor::previous_held), u32{record.loaded}, record.stock,
				record.slot, record.previous_loaded, u32{record.gate_open}, record.use.mask, record.previous_step, record.previous_stock,
				u32{record.previous_gate_open}, u32{record.previous_known});
			return refuse(refusal);
		}
		if (record.loaded && record.slot != record.stock && !write(rule::slot_of(fighter.port), record.stock))
			refuse("throw_break_write_failed");
		return;
	}
	if (record.loaded && (lookahead_of[0] || lookahead_of[1]))
		return refuse("throw_break_step_repeated");
	// A mirror match may run both fighters from one loaded moveset, where only the break windows count.
	if (!state.movesets_checked && (lookahead_of[0] || lookahead_of[1]))
	{
		state.movesets_checked = true;
		if (rule::shared_moveset(byte))
		{
			pbd_session_log.warning("Throw break rule: both fighters run the moveset at 0x%x in match %u; only break windows read ahead.",
				fighter.moveset, m_engine->session.matches);
		}
	}
	// The held mask a port's input update stores at tick `source`: frozen local words, arrived or predicted remote
	// words (arrived only on lockstep ticks), Practice's word before its delay, or the recording or stream.
	u32 stage = pc;
	session_runtime::boundary call{*m_engine, *m_match, *m_playback, *m_practice, *m_spectator, ppu, stage};
	const bool watched = m_spectator->channel && (!m_engine->direct_match.enabled() || m_engine->direct_match.live_inputs());
	const bool lockstep = state.peer && tick < m_engine->history.lockstep_ticks.size() && m_engine->history.lockstep_ticks[tick];
	const auto held_at = [&](u16 port, u32 source) -> std::optional<u16>
	{
		std::optional<u16> word;
		if (state.peer)
		{
			if (source >= m_engine->extent())
				return std::nullopt;
			if (port == m_match->peer.role)
				word = m_engine->history.live_fixed[source] ? std::optional<u16>{m_engine->history.live_inputs[source]} : std::nullopt;
			else if (lockstep)
				word = m_engine->history.peer_remote_arrival[source] >= 0 ? std::optional<u16>{m_engine->history.peer_remote_value[source]} : std::nullopt;
			else
				word = call.peer_remote_for(source, state.now);
		}
		else if (state.playback)
			word = watched ? m_spectator->channel->queued_pad(source, port) : m_engine->direct_match.recorded_word(source, port);
		else if (port == 0)
			word = rule::practice_word_at(row.throw_break[0], tick, source - lookahead_of[0]);
		return word ? std::optional<u16>{static_cast<u16>(mapped_mask(*word))} : std::nullopt;
	};
	const bool was_reading = record.previous_read;
	const rule::step_plan plan =
		rule::at_word_load(byte, address, static_cast<u32>(ppu.gpr[30]), tick, lookahead_of, row.throw_break, state.tech_rolls, spans, held_at);
	if (plan.refusal)
	{
		pbd_session_log.error("Throw break source at tick %u: port %u, move 0x%x frame %u, movesets 0x%x/0x%x, L %u, boundary %u, "
							  "lockstep %u; source %u available %u, previous step %u source %u available %u",
			tick, fighter.port, fighter.move, fighter.frame, fighter.moveset, fighter.move_moveset, plan.ahead, state.now, u32{lockstep},
			plan.use.source, u32{held_at(fighter.port, plan.use.source).has_value()}, record.previous_step, plan.use.previous_source,
			u32{held_at(fighter.port, plan.use.previous_source).has_value()});
		return refuse(plan.refusal);
	}
	rule::take_plan(record, plan);
	if (plan.slot && !write(rule::slot_of(fighter.port), *plan.slot))
		return refuse("throw_break_write_failed");
	if (plan.previous_held && !write(address + rule::actor::previous_held, *plan.previous_held))
		return refuse("throw_break_write_failed");
	// A line where a window starts reading ahead, and one for every press it moves: fired from ahead, a used copy masked, or
	// a press that came too early for its window.
	if ((plan.use.reads() && !was_reading) || plan.early || plan.masked || plan.missed)
	{
		const auto text = fmt::format("{\"type\":\"throw_break\",\"tick\":%u,\"port\":%u,\"move\":%u,\"frame\":%u,\"lookahead\":%u,\"mask\":%u,"
									  "\"source\":%u,\"word\":%u,\"stock\":%u,\"early\":%u,\"masked\":%u,\"missed\":%u,\"replayed\":%s}\n",
			tick, fighter.port, fighter.move, fighter.frame, plan.ahead, plan.use.mask, plan.use.source, plan.use.word, plan.stock, plan.early,
			plan.masked, plan.missed, json_bool(state.now != tick));
		if (m_match->peer.file)
			m_match->peer.file.write(text.data(), text.size());
		else
			pbd_session_log.notice("%s", text.substr(0, text.size() - 1));
	}
}

// A replay or watched game runs the rule as its recording or stream names it, whatever this PC's switch says.
const char* pbd::session_runtime::configure_throw_break_playback(rollback_engine& engine, const peer_match& match, const practice_state& practice, const spectator_state& spectator) noexcept
{
	if (match.peer.enabled || practice.rewind)
		return nullptr;
	const bool watched = spectator.channel && (!engine.direct_match.enabled() || engine.direct_match.live_inputs());
	const bool recorded = watched || engine.direct_match.throw_break_recorded();
	engine.throw_break.configure_playback(recorded);
	if (recorded && !watched)
		pbd_session_log.notice("Throw break rule: the replay reads ahead as its players' games did.");
	return nullptr;
}

// The live recording asks at each game and round start on the owner thread; a round start reads a lockstep tick, which
// is final.
std::optional<pbd::throw_break::lookahead_setting> pbd::session_runtime::throw_break_round_start(const rollback_engine& engine, bool round) noexcept
{
	const auto& state = engine.throw_break;
	if (state.on && state.peer && !state.applied)
		return std::nullopt;
	const auto value = state.recorded();
	if (!value.any() || !round)
		return value;
	const u32 tick = pbd::fn_hook::current_tick.load(std::memory_order_relaxed);
	if (state.executing != tick || state.side_row || !engine.history_contains(tick))
		return std::nullopt;
	const auto& row = engine.sample_at(tick);
	for (u32 port = 0; port < 2; ++port)
		if (!pbd::throw_break::settled_after(row.throw_break[port], tick))
			return std::nullopt;
	return value;
}

const char* pbd::rollback_session::configure_throw_break_playback() noexcept
{
	return m_engine ? session_runtime::configure_throw_break_playback(*m_engine, *m_match, *m_practice, *m_spectator) : nullptr;
}

std::optional<pbd::throw_break::lookahead_setting> pbd::rollback_session::throw_break_round_start(bool round) noexcept
{
	if (!m_engine)
		return pbd::throw_break::lookahead_setting{};
	return session_runtime::throw_break_round_start(*m_engine, round);
}
