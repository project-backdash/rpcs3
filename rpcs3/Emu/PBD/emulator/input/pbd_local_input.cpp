#include "stdafx.h"
#include "Emu/PBD/emulator/input/pbd_local_input.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/core/match/pbd_select_band.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

namespace pbd::session_runtime
{
	u16 local_input_steps::run()
	{
		lobby.selection_audio();
		// Taken before the selector's sample, which ends the selection on its last (neutral) word. A repick's selector also runs
		// on the chooser's PC, for the stage and the battle readback, but that player's own word passes through it.
		selector_runs = match.lobby.selection && match.lobby.selection->active();
		selector_owns = match.lobby.selection && match.lobby.selection->owns_input();
		selector_hidden = match.lobby.selection && match.lobby.selection->hidden();
		// With a legacy pad the ring itself carries the closing press. Mask before shortcuts or steering,
		// never after a selector has supplied its own word.
		const bool settings = pbd::settings_menu::claimed();
		physical &= ~pbd::settings_menu::legacy_pad_mask();
		raw = physical;
		if (!steer_selection())
			return 0;
		const u16 before = raw;
		filter_leave_chord(settings);
		if (engine.session.enabled && engine.session.mask_start)
		{
			raw &= ~u16{pad_bits::start};
			if ((before & pad_bits::start) && source < engine.rows.extent() && !engine.rows.session_start_masked_at[source])
			{
				engine.rows.session_start_masked_at.claim(source) = 1;
				engine.session.start_masked++;
				match.peer.file.write_line([&]
					{
						return pbd::json::object_writer{}
					        .string("type", "start_masked")
					        .integer("boundary", source)
					        .integer("before", before)
					        .integer("value", raw)
					        .integer("role", match.peer.role)
					        .line();
					});
			}
		}
		// While the shared panel or Settings menu holds this controller the sample is neutral before it is frozen,
		// so both games run the same word; held buttons stay out until released.
		if (match.peer.enabled)
		{
			// A word that a fixed selection or a repick made is no press of the player's, so a held button cannot blank it.
			const auto admitted = pbd::game_overlay::accept_local_sample(raw, physical, engine.game_overlay.claim,
				engine.game_overlay.ignore_until_release, selector_hidden || selector_owns, engine.game_overlay.hold_buttons, settings);
			raw = admitted.word;
			engine.game_overlay.hold_buttons = admitted.buttons;
		}
		// In-game lobby selection: the full handicap and the countdown's zero press change only this PC's sample
		// before it is frozen, so the other PC executes them like any press.
		if (!sample_selection_timer())
			return 0;
		return raw;
	}

	bool local_input_steps::steer_selection()
	{
		if (selector_runs)
		{
			const auto observed = selection.get(match.peer.role);
			std::optional<pbd::hidden_selection::tables> live;
			if (selector_owns && observed && observed->scene == pbd::supported_game::scene::character_select && observed->state == 3 &&
				observed->cursor == match.lobby.selection->target_cursor())
				live = pbd::hidden_selection::read_native_tables();
			if (!observed)
			{
				match.lobby.set->refuse("selection_state_unreadable", "The game selection state could not be verified.");
				lobby.end_at_guard("selection_state_unreadable", guard_record::detail);
				return false;
			}
			raw = match.lobby.selection->sample(source, *observed, raw, live ? &*live : nullptr);
			if (!match.lobby.selection->healthy())
			{
				match.lobby.set->refuse(
					match.lobby.selection->error(), fmt::format("Native selection refusal: scene %u/%u, state %u, cursor %u, pad role %u, source %u.",
														observed->scene, observed->subscene, observed->state, observed->cursor, observed->pad_role, source));
				lobby.end_at_guard("lobby_selection_refused", guard_record::detail);
				return false;
			}
			// The loading card that covered a hidden selection gives way to the panel; a repick never showed one.
			if (selector_hidden && match.lobby.selection->complete())
				pbd::game_overlay::publish(engine.game_overlay.panel);
		}
		else
			raw = pbd::fn_hook::steer_stage_sample(match.peer.role, source, raw);

		return true;
	}

	void local_input_steps::filter_leave_chord(bool settings)
	{
		if (engine.session.enabled)
		{
			// Select never reaches the game in a session; Start + Select held session_leave_hold_ticks ends it. The
			// masked value is frozen before it is sent, so both peers run it.
			const u16 chord = selector_runs && !selector_hidden ? physical : raw;
			const bool select = (chord & pad_bits::select) != 0;
			const bool start = (chord & pad_bits::start) != 0;
			const bool combo = select && start;
			if (source >= engine.session.leave_next_source)
			{
				engine.session.leave_next_source = source + 1;
				if ((match.lobby.set || match.peer.delay.opponent_delay) && match.peer.live.enabled)
				{
					// The in-game menu's request arrives here even while the menu holds the controller; the shortcut only
					// while the game has it.
					auto& choice = match.peer.delay.choice;
					const u32 previous = choice.pending;
					const bool asked = choice.take_menu(match.peer.delay.input_delay);
					if (!selector_runs && !engine.game_overlay.claim && !settings)
						raw = choice.shortcut(raw, match.peer.delay.input_delay);
					// Even an unchanged choice must replace a stale request clamped by the floor or rejected by the lock.
					if (asked || previous != choice.pending)
					{
						if (engine.live_stats && !match.peer.delay.opponent_delay)
							engine.live_pub.next_delay(choice.pending);
						pbd::session_runtime::publish_delay_board(match);
					}
				}
				engine.session.leave_start_held = start && (combo || engine.session.leave_start_held);
				// Settings owns the closing press through release. Count only a fresh hold in the game.
				engine.session.leave_hold = combo && !settings ? engine.session.leave_hold + 1 : 0;
				if (select)
					engine.session.selects_masked++;
				if (engine.session.leave_hold == session_leave_hold_ticks && engine.session.pending_end == collecting)
				{
					engine.session.pending_end = user_stopped;
					pbd_session_log.warning("Start + Select held for %u samples through %u: the player leaves the session.", session_leave_hold_ticks, source);
					match.peer.file.write_line([&]
						{
							return pbd::json::object_writer{}
						        .string("type", "leave_hold")
						        .integer("boundary", source)
						        .integer("samples", session_leave_hold_ticks)
						        .integer("role", match.peer.role)
						        .line();
						});
				}
				if (engine.live_stats)
					engine.live_pub.leave(select && !settings, std::min<u32>(engine.session.leave_hold, session_leave_hold_ticks) * 1000 / 60);
			}
			// Each value is accepted once per sample and frozen, so the hold state read here is the one this sample set.
			if (select)
				raw &= static_cast<u16>(~pad_bits::select);
			if (combo || (start && engine.session.leave_start_held))
				raw &= static_cast<u16>(~pad_bits::start);
		}
	}

	std::optional<pbd::costume_select::card> local_input_steps::sample_costume(bool expired)
	{
		if (!match.lobby.channel || !pbd::set_channel::in_game(match.lobby.channel->identity()) || (selector_runs && selector_owns))
			return {};
		const auto& set = match.lobby.channel->identity();
		if (!set.left.custom_fields && !set.right.custom_fields)
			return {};
		auto& menu = match.lobby.costume_rows[match.peer.role];
		const auto seen = selection.get(match.peer.role);
		if (!seen)
		{
			if (menu.open())
				raw = 0;
			return {};
		}
		const auto choice = menu.sample(*seen, raw, expired, []
			{
				return pbd::hidden_selection::read_native_tables();
			},
			[&]
			{
				const auto& player = match.peer.role ? set.right : set.left;
				return pbd::custom_wire::choices(player.look_table, seen->base_character);
			});
		if (choice.controller_setup)
			pbd::settings_menu::request_controls_open(pbd::controllers::read_display().device);
		raw = choice.word.value_or(raw);
		pbd::costume_panel::publish_row(engine.generation, match.peer.role, menu);
		return choice.picked;
	}

	bool local_input_steps::sample_selection_timer()
	{
		if (match.lobby.select_timer && match.lobby.select_timer->selecting())
		{
			auto& select_clock = *match.lobby.select_timer;
			const auto select_now = lobby.select_view(selection);
			const bool had_character = select_clock.character_deadline().has_value(), had_stage = select_clock.stage_deadline().has_value();
			const auto deadline = select_clock.character_deadline();
			const bool expired = deadline && source >= *deadline;
			const auto costume = sample_costume(expired);
			raw = select_clock.sample(source, select_now, raw, std::max(match.peer.phase.lock_delay, match.peer.delay.input_delay));
			if (costume && raw)
			{
				raw = costume->confirm;
				match.lobby.look_slot_own = costume->slot ? *costume->slot + 1 : 0;
			}
			if (const char* refusal = select_clock.refusal())
			{
				pbd::select_band::hide(engine.generation);
				match.lobby.set->refuse(refusal, fmt::format("Native selection refusal: scene %u, states %u/%u, handicap %u/%u, source %u.", select_now.scene,
													 select_now.state[0], select_now.state[1], select_now.handicap[0], select_now.handicap[1], source));
				lobby.end_at_guard("lobby_selection_timer_refused", guard_record::detail);
				return false;
			}
			// The countdown band, published after the word is decided and never fed back into it.
			if (!match.lobby.select_band_source || source > *match.lobby.select_band_source)
			{
				match.lobby.select_band_source = source;
				const auto& identity = match.lobby.channel->identity();
				const auto& opponent = identity.local_side == pbd::set_channel::side::left ? identity.right : identity.left;
				pbd::select_band::publish_view(engine.generation, select_clock.status(source, select_now), select_now, match.peer.role, opponent.name);
			}
			if (!had_character && select_clock.character_deadline())
				pbd_session_log.notice("Lobby set: character select from boundary %u; its countdown ends at %u.", source, *select_clock.character_deadline());
			if (!had_stage && select_clock.stage_deadline())
			{
				pbd_session_log.notice("Lobby set: stage select (role %u picks) from boundary %u; its countdown ends at %u.",
					select_now.stage_owner, source, *select_clock.stage_deadline());
				if (select_clock.random_stage() && select_clock.stage_stop() != select_clock.stage_deadline())
					pbd_session_log.notice("Lobby set: random stage: this PC's roulette stop press starts at boundary %u.", *select_clock.stage_stop());
			}
			if (!select_clock.selecting())
				pbd_session_log.notice("Lobby set: the selection ended at boundary %u.", source);
		}
		return true;
	}
} // namespace pbd::session_runtime
