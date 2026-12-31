#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_call.h"
#include "Emu/PBD/emulator/rollback/pbd_undo_capture.h"
#include "Emu/PBD/emulator/rollback/pbd_throw_break_view.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/practice/pbd_throw_break_rule.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

using namespace pbd::session_runtime;

namespace
{
	namespace rule = pbd::throw_break;

	constexpr auto guest_read = [](u32 at, auto& value)
	{
		return pbd::guest_memory::read(at, value);
	};

	// The rule at one probe of one fighter's step. Guest writes are logged for undo first, so a rollback restores them with
	// the tick.
	struct probe : tick_call
	{
		const spectator_state& spectator;
		const u32 pc, address; // the probed instruction and the fighter's actor
		const u16 loaded_port;
		rule::session_state& state = engine.throw_break;
		rule::port_record& record = row.throw_break[loaded_port];

		void refuse(const char* reason) noexcept
		{
			pbd_session_log.error("Throw break rule refused at tick %u (pc 0x%x, actor 0x%x): %s", index, pc, address, reason);
			end_at_guard(reason);
		}
		bool write(u32 at, u32 value) noexcept
		{
			return write_with_undo(ppu, at, value);
		}

		// A punch check alongside a sequence takes only its latch from the word ahead, and a button command only its own
		// buttons. Version 2 replaced the direction fields instead. A blanked Practice step built the fields from nothing held
		// and keeps them that way.
		void enter_scan() noexcept
		{
			if (record.blanked)
				return;
			if (record.scan_latch)
			{
				const u32 at = address + pbd::actor_field::escape_latch;
				const auto current = pbd::guest_memory::read<u32>(at);
				if (!current)
					return refuse("throw_break_view_unreadable");
				const u32 wanted = rule::latch_word(*current, *record.scan_latch);
				if (*current != wanted && !write(at, wanted))
					refuse("throw_break_write_failed");
				return;
			}
			if (record.scan_buttons.mask)
			{
				const u32 at = address + pbd::actor_field::buttons - 2;
				const auto current = pbd::guest_memory::read<u32>(at);
				if (!current)
					return refuse("throw_break_view_unreadable");
				const u16 stock = static_cast<u16>(*current);
				const u16 wanted = record.scan_buttons.apply(stock);
				if (wanted != stock && !record.saved_buttons)
				{
					if (!write(at, (*current & 0xffff0000u) | wanted))
						return refuse("throw_break_write_failed");
					record.saved_buttons = stock;
				}
				return;
			}
			if (record.view && !record.view_written)
				swap_directions(true);
		}
		void leave_scan() noexcept
		{
			if (record.saved_buttons)
			{
				const u32 at = address + pbd::actor_field::buttons - 2;
				const auto current = pbd::guest_memory::read<u32>(at);
				if (!current)
					return refuse("throw_break_view_unreadable");
				const u32 mask = record.scan_buttons.mask;
				if (!write(at, (*current & ~mask) | (*record.saved_buttons & mask)))
					return refuse("throw_break_write_failed");
				record.saved_buttons.reset();
				return;
			}
			if (record.view_written)
				swap_directions(false);
		}
		void swap_directions(bool entering) noexcept
		{
			const u32 fields = address + pbd::actor_field::direction_held;
			const auto error = rule::direction_view(record, entering, [fields]
				{
					return pbd::guest_memory::read<u32>(fields);
				},
				[&](u32 value)
				{
					return write(fields, value);
				});
			if (error)
				refuse(error);
		}

		// The game latches the step: it must have used the planned word, and the stock word goes back into the port's slot.
		void latch(const rule::actor_view& fighter) noexcept
		{
			if (!record.can_latch(address))
				return;
			const rule::step_registers step{static_cast<u16>(ppu.gpr[7]), static_cast<u16>(ppu.gpr[6])};
			rule::note_step(record, fighter, step.held);
			if (const char* refusal = rule::check_latch_entry(guest_read, address, fighter, record, step))
			{
				pbd_session_log.error("Throw break step at tick %u: held 0x%x pressed 0x%x, +0x6c4 0x%x; loaded %u, stock 0x%x, slot 0x%x, +0x6c4 "
									  "planned 0x%x (gate %u, mask 0x%x); previous step %u stock 0x%x (gate %u, known %u)",
					index, step.held, step.pressed, pbd::guest_memory::word(address + pbd::actor_field::previous_held), u32{record.loaded()}, record.stock,
					record.slot, record.previous_loaded, u32{record.gate_open}, record.use.mask, record.previous_step, record.previous_stock,
					u32{record.previous_gate_open}, u32{record.previous_known});
				return refuse(refusal);
			}
			restore_slot();
		}

		void restore_slot() noexcept
		{
			if (record.loaded() && record.slot != record.stock && !write(rule::slot_of(loaded_port), record.stock))
				refuse("throw_break_write_failed");
		}

		// The game loads the port's word: a window that reads ahead gets the word of a later tick.
		void load_word(const rule::actor_view& fighter) noexcept
		{
			const auto lookahead_of = state.lookahead_of(row.throw_break);
			if (record.loaded() && (lookahead_of[0] || lookahead_of[1]))
				return refuse("throw_break_step_repeated");
			// Only the old bank rule distinguishes a shared moveset from two separate banks.
			if (record.bank_rule && !state.movesets_checked && (lookahead_of[0] || lookahead_of[1]))
			{
				state.movesets_checked = true;
				if (rule::shared_moveset(guest_read))
				{
					pbd_session_log.warning("Throw break rule: both fighters run the moveset at 0x%x in match %u; only break windows read ahead.",
						fighter.moveset, engine.session.matches);
				}
			}
			// The held mask a port's input update stores at tick `source`: frozen local words, arrived or predicted remote
			// words (arrived only on lockstep ticks), Practice's word before its delay, or the recording or stream.
			const input_readiness remote = readiness();
			const bool watched = follows_live_match(engine.direct_match, spectator);
			const bool lockstep = state.peer && index < engine.rows.lockstep_ticks.size() && engine.rows.lockstep_ticks[index];
			const auto held_at = [&](u16 port, u32 source) -> std::optional<u16>
			{
				std::optional<u16> word;
				if (state.peer)
				{
					if (source >= engine.rows.extent())
						return std::nullopt;
					if (port == match.peer.role)
						word = engine.rows.live_fixed[source] ? std::optional<u16>{engine.rows.live_inputs[source]} : std::nullopt;
					else if (lockstep)
						word = engine.rows.peer_remote_arrival[source] >= 0 ? std::optional<u16>{engine.rows.peer_remote_value[source]} : std::nullopt;
					else
						word = remote.remote_word(source, state.now);
				}
				else if (state.playback)
					word = watched ? spectator.channel->queued_pad(source, port) : engine.direct_match.recorded_word(source, port);
				else if (port == 0)
					word = rule::practice_word_at(row.throw_break[0], index, source - lookahead_of[0]);
				return word ? std::optional<u16>{static_cast<u16>(pbd::pad_bits::mapped_mask(*word))} : std::nullopt;
			};
			const auto spans = [&](u32 move, u32 moveset)
			{
				return state.spans.get(guest_read, move, moveset, record.bank_rule);
			};
			const bool was_reading = record.previous_read;
			const rule::step_plan plan =
				rule::at_word_load(guest_read, address, fighter, static_cast<u32>(ppu.gpr[30]), index, lookahead_of, row.throw_break, state.tech_rolls, spans, held_at);
			if (plan.refusal)
			{
				pbd_session_log.error("Throw break source at tick %u: port %u, move 0x%x frame %u, movesets 0x%x/0x%x, L %u, boundary %u, "
									  "lockstep %u; source %u available %u, previous step %u source %u available %u",
					index, fighter.port, fighter.move, fighter.frame, fighter.moveset, fighter.move_moveset, plan.ahead, state.now, u32{lockstep},
					plan.use.source, u32{held_at(fighter.port, plan.use.source).has_value()}, record.previous_step, plan.use.previous_source,
					u32{held_at(fighter.port, plan.use.previous_source).has_value()});
				return refuse(plan.refusal);
			}
			rule::take_plan(record, plan);
			if (plan.use.reads() && state.peer && fighter.port != match.peer.role)
				match.peer.confirmation.read_ahead(index);
			if (plan.slot && !write(rule::slot_of(fighter.port), *plan.slot))
				return refuse("throw_break_write_failed");
			if (plan.previous_held && !write(address + pbd::actor_field::previous_held, *plan.previous_held))
				return refuse("throw_break_write_failed");
			// A line where a window starts reading ahead, and one for every press it moves: fired from ahead, a used copy masked, or
			// a press that came too early for its window.
			if ((plan.use.reads() && !was_reading) || plan.early || plan.masked || plan.missed)
				log_plan(fighter, plan);
		}

		void log_plan(const rule::actor_view& fighter, const rule::step_plan& plan)
		{
			pbd::try_optional([&]
				{
					const auto text = pbd::json::object_writer{}
				                          .string("type", "throw_break")
				                          .integer("tick", index)
				                          .integer("port", fighter.port)
				                          .integer("move", fighter.move)
				                          .integer("frame", fighter.frame)
				                          .integer("lookahead", plan.ahead)
				                          .integer("mask", plan.use.mask)
				                          .integer("source", plan.use.source)
				                          .integer("word", plan.use.word)
				                          .integer("stock", plan.stock)
				                          .integer("early", plan.early)
				                          .integer("masked", plan.masked)
				                          .integer("missed", plan.missed)
				                          .boolean("replayed", state.now != index)
				                          .line();
					if (match.peer.file)
						match.peer.file.write(text.data(), text.size());
					else
						pbd_session_log.notice("%s", text.substr(0, text.size() - 1));
				});
		}
	};
} // namespace

// The throw break rule at its probes on the owner thread.
void pbd::rollback_session::throw_break_probe(ppu_thread& ppu, u32 pc) noexcept
{
	if (ppu.id != pbd::supported_game::main_ppu_id || !m_engine || !m_engine->active.load(std::memory_order_relaxed) || !m_engine->throw_break.on)
		return;
	const auto& state = m_engine->throw_break;
	if (!state.executing)
		return;
	const u32 tick = *state.executing;
	update_sample* const repeat = state.side_row ? diagnostic_hooks::repeat_sample(*m_engine) : nullptr;
	update_sample& row = repeat ? *repeat : m_engine->rows.claim_sample(tick);
	const u32 address = static_cast<u32>(ppu.gpr[31]);
	const auto step = [&](u16 port)
	{
		return probe{{*m_engine, *m_match, ppu, tick, row}, *m_spectator, pc, address, port};
	};
	const auto loaded = rule::loaded_port(row.throw_break, address);
	if (pc == rule::scan_entry || pc == rule::scan_exit)
	{
		if (loaded)
			return pc == rule::scan_entry ? step(*loaded).enter_scan() : step(*loaded).leave_scan();
		return;
	}
	const auto fighter = rule::read_actor_checked(guest_read, address);
	if (pc == rule::latch_entry && loaded && (!fighter || fighter->port != *loaded))
		return step(*loaded).restore_slot();
	if (!fighter)
		return;
	if (pc == rule::latch_entry)
		return step(fighter->port).latch(*fighter);
	step(fighter->port).load_word(*fighter);
}

// A replay or watched game runs the rule as its recording or stream names it, whatever this PC's switch says.
void pbd::session_runtime::configure_throw_break_playback(const pbd::direct_match& direct_match, pbd::throw_break::session_state& throw_break,
	bool peer_enabled, const practice_state& practice, const spectator_state& spectator) noexcept
{
	if (peer_enabled || practice.enabled)
		return;
	const bool watched = follows_live_match(direct_match, spectator);
	const bool recorded = watched || direct_match.throw_break_recorded();
	throw_break.configure_playback(recorded);
	if (recorded && !watched)
		pbd_session_log.notice("Throw break rule: the replay reads ahead as its players' games did.");
}

// The live recording asks at each game and round start on the owner thread; a round start reads a lockstep tick, which
// is final.
std::optional<pbd::throw_break::lookahead_setting> pbd::session_runtime::throw_break_round_start(
	const pbd::throw_break::session_state& state, const tick_rows& rows, bool round) noexcept
{
	if (state.on && state.peer && !state.applied)
		return std::nullopt;
	const auto value = state.recorded();
	if (!value.any() || !round)
		return value;
	const u32 tick = pbd::fn_hook::current_tick.load(std::memory_order_relaxed);
	if (state.executing != tick || state.side_row || !rows.contains(tick))
		return std::nullopt;
	const auto& row = rows.sample_at(tick);
	for (u32 port = 0; port < 2; ++port)
		if (!pbd::throw_break::settled_after(row.throw_break[port], tick))
			return std::nullopt;
	return value;
}

std::optional<pbd::throw_break::lookahead_setting> pbd::rollback_session::throw_break_round_start(bool round) noexcept
{
	if (!m_engine)
		return pbd::throw_break::lookahead_setting{};
	return session_runtime::throw_break_round_start(m_engine->throw_break, m_engine->rows, round);
}
