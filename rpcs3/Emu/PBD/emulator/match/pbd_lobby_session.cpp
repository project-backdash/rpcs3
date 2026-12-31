// The lobby at the boundary: its commands, the VS cards and set notices, the session wait and its Leave, the
// selection's sound and timer, and the start of a lobby set (its checks: pbd_lobby_start.cpp).
#include "stdafx.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/match/pbd_notice_art.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"
#include "Emu/PBD/core/match/pbd_set_waiting_commands.h"
#include "Emu/PBD/core/match/pbd_vs_cards.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/emulator/match/pbd_lobby_command_steps.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"

void pbd::session_runtime::lobby_session::fail(const char* fault)
{
	const auto channel = match.lobby.channel ? match.lobby.channel->error() : std::string();
	pbd_session_log.error("Guard '%s' failed at boundary %u%s%s.", fault, engine.next_index, channel.empty() ? "" : "; set channel: ", channel);
	end_at_guard(fault, guard_record::detail);
}

bool pbd::session_runtime::lobby_session::output_ended_session()
{
	if (match.lobby.channel && match.lobby.channel->retrying() && !std::exchange(match.lobby.output_failure_logged, true))
		pbd_session_log.warning("Lobby event output is blocked. The writer will retry in order.");
	if (!match.lobby.channel || !match.lobby.channel->output_failed())
		return false;
	if (match.lobby.set && match.lobby.set->active())
	{
		if (!std::exchange(match.lobby.output_failure_logged, true))
			pbd_session_log.error("Lobby event output failed (%s). The game continues without a reportable result.", match.lobby.channel->error());
		return false;
	}
	finish(output_failed);
	return true;
}

bool pbd::session_runtime::lobby_session::poll_command()
{
	if (output_ended_session() || !match.lobby.set || !match.lobby.set->can_continue())
		return false;
	if (match.lobby.set->complete())
	{
		// Local sealing proves neither delivery of our last segment nor the other result. Keep authenticated
		// menu retransmits alive until show_post_set acknowledges the service's agreement of both results.
		const auto sealed = match.lobby.set->sealed_game();
		if (sealed && sealed->terminal)
			match.peer.link.terminal_epoch.store(match.peer.link.auth.epoch(), std::memory_order_release);
	}
	if (match.lobby.pending_command)
		return false;
	const auto now = session_clock::now();
	if (now < match.lobby.next_poll)
		return false;
	match.lobby.next_poll = now + std::chrono::milliseconds(8);
	pbd::stall_metrics::scope measure_command("set_command_read", engine.next_index, 0, true, 200'000);
	auto parsed = match.lobby.channel->next_command(match.lobby.channel->identity().game_number);
	if (!parsed.value)
	{
		if (parsed.error != "unavailable" && !play_on_past(parsed.error))
		{
			pbd_session_log.error("Lobby command failed: %s", parsed.error);
			match.lobby.set->refuse("invalid_command", "The lobby command could not be verified.");
			end_at_guard("invalid_command", guard_record::detail);
		}
		return false;
	}
	using pbd::set_channel::command_kind;
	const auto& command = *parsed.value;
	// The next set against the same opponent continues like the next game: same session, seed, options and delay, new
	// set identity and score.
	const bool next_set = command.kind == command_kind::next_set;
	if (command.kind == command_kind::continue_game || next_set)
	{
		// It follows a result this game has not reached yet, so it waits in its place until then.
		const auto sealed = match.lobby.set->sealed_game();
		if (!sealed)
			return false;
		log_ignored_fields(command);
		return lobby_command_steps{*this, command, next_set, *sealed}.run();
	}
	if (command.kind == command_kind::stream_status && command.unusable.empty())
	{
		if (!match.lobby.set->apply_stream_status(command))
			fail("stream_status_not_applied");
		return false;
	}
	if (command.kind == command_kind::chat_overlay || command.kind == command_kind::vs_cards || command.kind == command_kind::rank_stakes ||
		command.kind == command_kind::stream_status)
	{
		display_command(command);
		return false;
	}
	if ((command.kind == command_kind::show_post_set || command.kind == command_kind::choice_rejected) && !match.lobby.set->complete())
	{
		// It asks to show choices the game is not at yet. It changes nothing, and the fight goes on.
		if (match.lobby.channel->try_acknowledge(command))
			pbd_session_log.warning("Lobby command %llu skipped: it shows post-set choices and the game has no confirmed result.",
				static_cast<unsigned long long>(command.serial));
		return false;
	}
	// The PBD-MENU-1 file remains the only visible controller surface. Its snapshot is applied before this JSON ACK: the one
	// already shown, when it was read before its command, or a newer one.
	if (const auto applied = pbd::lobby_set::take_menu_command(std::move(*parsed.value), engine.game_overlay.panel, match.lobby.pending_command,
			match.lobby.menu_generation))
	{
		pbd_session_log.notice("Lobby command %llu applied by in-game menu generation %llu, read before the command.",
			static_cast<unsigned long long>(applied->serial), static_cast<unsigned long long>(engine.game_overlay.panel.generation));
		menu_command(*applied);
	}
	return false;
}

// A show_post_set, choice_rejected or end_set whose panel has been applied (pbd::lobby_set::take_menu_command and
// menu_panel_applied): acknowledged, and an end_set ends the session.
void pbd::session_runtime::lobby_session::menu_command(const pbd::set_channel::command& command)
{
	using pbd::set_channel::command_kind;
	// The lobby ended the set (completed, a player left, the service was lost, a disputed result): the session ends as
	// lobby_set_ended, which the launcher shows as a neutral end, never as either player stopping it.
	if (command.kind == command_kind::end_set)
	{
		pbd_session_log.warning("Lobby set ended by the lobby (%s): the session ends as lobby_set_ended.", command.reason);
		// Fade this session to black while the launcher takes over.
		pbd::set_notices::hand_off(engine.generation, pbd::steady_ms());
		finish(lobby_set_ended);
	}
	if (!match.lobby.channel->acknowledge(command))
	{
		if (command.kind == command_kind::end_set)
			pbd_session_log.error("Lobby ending applied but its acknowledgement failed (%s).", match.lobby.channel->error());
		else
			fail("menu_command_not_acknowledged");
		return;
	}
	if (!match.lobby.set)
		return;
	const auto sealed = match.lobby.set->sealed_game();
	if (pbd::lobby_set::terminal_results_acknowledged(match.lobby.set->complete(), sealed && sealed->terminal, command.kind))
	{
		std::lock_guard lock(match.peer.rx.mutex);
		match.peer.link.auth.retire();
		match.peer.rx.queue.clear();
	}
}

// Service safe commands in order while a peer wait holds; an ending needs no menu panel.
bool pbd::session_runtime::lobby_session::wait_end()
{
	if (!engine.active.load())
		return true;
	if (output_ended_session())
		return true;
	if (!match.lobby.channel || !match.lobby.set || !match.lobby.set->can_continue())
		return false;
	const auto now = session_clock::now();
	if (now < match.lobby.next_poll)
		return false;
	match.lobby.next_poll = now + std::chrono::milliseconds(8);
	bool played_on = false;
	const bool ended = pbd::lobby_set::poll_wait_commands(*match.lobby.channel, match.lobby.pending_command, [&](const pbd::set_channel::command& command)
		{
			if (command.kind == pbd::set_channel::command_kind::stream_status && command.unusable.empty())
			{
				if (!match.lobby.set->apply_stream_status(command))
					fail("stream_status_not_applied");
			}
			else
				display_command(command);
			return engine.active.load();
		},
		[&](const pbd::set_channel::command& command)
		{
			menu_command(command);
		},
		[&](const std::string& error)
		{
			played_on = play_on_past(error);
			if (played_on)
				return;
			pbd_session_log.error("Lobby command failed while waiting: %s", error);
			match.lobby.set->refuse("invalid_command", "The lobby command could not be verified.");
			end_at_guard("invalid_command", guard_record::detail);
		});
	return ended && !played_on;
}

// A command that cannot be read ends nothing while a game is still to be played: it stays where it is, and the set ends
// for it once the game is over and only the lobby's word can take the set on.
bool pbd::session_runtime::lobby_session::play_on_past(const std::string& error)
{
	if (match.lobby.set->complete())
		return false;
	if (!std::exchange(match.lobby.unreadable_command_logged, true))
		pbd_session_log.warning("Lobby command could not be read (%s): the game goes on.", error);
	return true;
}

// Names the first command with an invalid optional display field, and PLAYER DATA records apart, so a launcher mistake
// is found.
void pbd::session_runtime::lobby_session::log_ignored_fields(const pbd::set_channel::command& command)
{
	std::vector<std::string> records, others;
	for (const auto& name : command.ignored)
		(name.ends_with(".record") || name.ends_with(".records") ? records : others).push_back(name);
	const auto name_once = [&](const std::vector<std::string>& names, bool& logged)
	{
		if (names.empty() || logged)
			return;
		logged = true;
		pbd_session_log.warning("Lobby command %llu: %s read as left out (invalid).", static_cast<unsigned long long>(command.serial),
			fmt::merge(names, ", "));
	};
	name_once(others, match.lobby.ignored_logged);
	name_once(records, match.lobby.records_ignored_logged);
}

// Apply and acknowledge display-only commands for chat, card visibility, mode, fighter captions, stakes, placement counts and
// the PLAYER DATA records. No acknowledgement ends the fight here: one that cannot be written now is tried again with its
// command, which the next look reads once more.
void pbd::session_runtime::lobby_session::display_command(const pbd::set_channel::command& command)
{
	using pbd::set_channel::command_kind;
	if (!command.unusable.empty())
	{
		if (match.lobby.channel->try_acknowledge(command))
			pbd_session_log.warning("Lobby command %llu skipped, its content cannot be used (%s): what was shown stays.",
				static_cast<unsigned long long>(command.serial), command.unusable);
		return;
	}
	log_ignored_fields(command);
	if (command.kind == command_kind::rank_stakes)
	{
		// Stakes and placement counts show from the next fresh boundary; a named record shows from the next barrier
		// both PCs reach with it.
		match.lobby.rank_stakes = command.stakes;
		match.lobby.placements = command.placements;
		match.lobby.channel->hold_records(command);
		match.lobby.channel->try_acknowledge(command);
		return;
	}
	if (command.kind == command_kind::chat_overlay)
	{
		// Drawing owns an immutable host snapshot only. A command is acknowledged after that snapshot is applied.
		if (!pbd::corner_chat::publish(static_cast<u64>(Emu.GetEmulationIdentifier()), command.visible, command.additions))
		{
			pbd_session_log.warning("The lobby chat could not be displayed; the match continues.");
			pbd::corner_chat::clear();
		}
		match.lobby.channel->try_acknowledge(command);
		return;
	}
	// Card visibility takes effect at the next fresh boundary; mode and fighter captions also feed the set notices.
	match.lobby.vs_mode = command.mode;
	match.lobby.vs_characters = command.characters;
	match.lobby.vs_cards_on = command.visible;
	// A set's start in a game held ready since before the launcher finished the notices' pictures.
	pbd::notice_art::retry(std::chrono::steady_clock::now());
	if (!command.visible)
		pbd::vs_cards::hide(engine.generation);
	match.lobby.channel->try_acknowledge(command);
}

// Composes the VS cards for this fresh boundary. Display only, and never in a re-execution.
void pbd::session_runtime::lobby_session::publish_vs_cards(u32 scene)
{
	if (!match.lobby.channel || !match.lobby.vs_cards_on)
		return;
	// Outside the VS screens only the boundary that leaves them publishes (the hidden cards); a fight's boundaries cost nothing.
	const bool vs = pbd::vs_cards::vs_scene(scene);
	if (!vs && !match.lobby.vs_cards_shown)
		return;
	match.lobby.vs_cards_shown = vs;
	if (!vs)
		return pbd::vs_cards::hide(engine.generation);
	const auto& identity = match.lobby.channel->identity();
	pbd::vs_cards::set_view set;
	set.names = {identity.left.name, identity.right.name};
	set.characters = {match.lobby.vs_characters[0], match.lobby.vs_characters[1]};
	set.plates = pbd::set_notices::plates(engine.generation);
	set.local = identity.local_side == pbd::set_channel::side::left ? 0u : 1u;
	set.game_number = identity.game_number;
	set.first_to = identity.first_to_games;
	set.games = pbd::rank_stakes::score{identity.games.left, identity.games.right};
	if (match.lobby.vs_mode == pbd::set_channel::card_mode::ranked)
		set.stakes = match.lobby.rank_stakes;
	pbd::vs_cards::publish_view(engine.generation, set, scene);
}

// Publish notices from fresh live-boundary observations without changing guest memory.
// See docs/design/lobby-presentation.md.
void pbd::session_runtime::lobby_session::publish_set_notices(u32 scene, const match_pass& view)
{
	if (!match.lobby.channel)
		return;
	pbd::set_notices::set_view set;
	const bool fight = pbd::supported_game::battle_scene(scene);
	const u32 pending = fight ? view.pending_phase().value_or(~0u) : ~0u;
	set.now = pbd::set_notices::screen_of(scene, pending);
	set.intro_side = pbd::set_notices::intro_side_of(scene, pending);
	if (set.now == pbd::set_notices::screen::vs && !match.lobby.vs_seen)
	{
		match.lobby.vs_seen = true;
		publish_game_overlay();
	}
	if (set.now == pbd::set_notices::screen::round_intro || set.now == pbd::set_notices::screen::fight)
		match.lobby.fight_seen = true;
	using pbd::set_channel::card_mode;
	set.mode = match.lobby.vs_mode == card_mode::ranked ? pbd::set_notices::set_mode::ranked :
	           match.lobby.vs_mode == card_mode::quick  ? pbd::set_notices::set_mode::quick :
	                                                      pbd::set_notices::set_mode::lobby;
	const auto& identity = match.lobby.channel->identity();
	set.names = {identity.left.name, identity.right.name};
	set.characters = {match.lobby.vs_characters[0], match.lobby.vs_characters[1]};
	set.ranks = profiles().with_kept_promotions({identity.left.rank, identity.right.rank});
	set.rank_profiles = identity.rank_profiles;
	set.placements = match.lobby.placements;
	set.local = identity.local_side == pbd::set_channel::side::left ? 0u : 1u;
	set.game_number = identity.game_number;
	set.first_to = identity.first_to_games;
	set.games = {identity.games.left, identity.games.right};
	set.replay = match.lobby.game_replay;
	set.stakes = match.lobby.rank_stakes;
	if (pbd::rank_screens::enabled())
		set.game_stakes = pbd::rank_screens::armed().stake;
	set.first_intro = !match.lobby.fight_seen;
	pbd::set_notices::sample_placements(set, [&]
		{
			u32 mode = 0, players = 0, humans = 0;
			if (read_word(pbd::supported_game::game_mode_address, mode) && read_word(game_address::player_count, players) &&
				read_word(game_address::human_mask, humans))
				set.plate_drawn = {pbd::game_profile::plate_drawn(mode, players, humans, 0), pbd::game_profile::plate_drawn(mode, players, humans, 1)};
		}, [&](u32 side)
		{
			u32 change = 0;
			return read_word(pbd::game_profile::change_address(side), change) && change == pbd::game_profile::change_promoted;
		});
	pbd::set_notices::publish_view(engine.generation, set);
}

// The launcher's panel for the overlay: behind the loading cover while the lobby's hidden selection or direct load runs, up to
// this game's first VS frame, where the cover lifts so the stock VS screen and the cards over it show.
void pbd::session_runtime::lobby_session::publish_game_overlay()
{
	const bool loading = (match.lobby.preselect && !match.lobby.battle_seen) || (match.lobby.selection && match.lobby.selection->hidden()) ||
	                     match.lobby.rematch.straight_to_vs();
	pbd::game_overlay::publish(loading && !match.lobby.vs_seen ? pbd::game_overlay::selection_card(engine.game_overlay.panel) : engine.game_overlay.panel);
}

// The Leave on the "Waiting for <name>'s game to load..." box (pbd::session_wait): a two-PC session offers it, a lobby set's
// ends the set with no result, any other session's ends the session.
pbd::session_wait::leave_kind pbd::session_runtime::lobby_session::session_wait_leave()
{
	if (!engine.session.enabled || !match.peer.enabled)
		return pbd::session_wait::leave_kind::none;
	return match.lobby.set ? pbd::session_wait::leave_kind::set : pbd::session_wait::leave_kind::session;
}

// The player left a wait held for the other PC: a lobby set writes leave peer_wait, which never costs the seat, and the
// session ends as user_stopped.
void pbd::session_runtime::lobby_session::leave_session_wait(u32 boundary)
{
	if (match.lobby.set && !match.lobby.leave_decided.exchange(true))
	{
		if (match.lobby.set->leave_peer_wait())
			pbd_session_log.warning("Lobby set: the player left while waiting for the other PC at boundary %u; leave peer_wait written.", boundary);
		else
			pbd_session_log.error("Lobby set: the leave peer_wait event at boundary %u could not be written.", boundary);
	}
	else
		pbd_session_log.warning("The player left the session while waiting for the other PC at boundary %u.", boundary);
	finish(user_stopped);
}

// Mutes the hidden selection through the loading scenes and restores the volume at the first VS frame.
void pbd::session_runtime::lobby_session::selection_audio()
{
	const bool selecting =
		((match.lobby.selection && match.lobby.selection->hidden()) || match.lobby.rematch.straight_to_vs()) && !match.lobby.vs_seen;
	if (selecting && !match.lobby.selection_audio_muted)
	{
		if (!engine.game_overlay.audio_muted)
		{
			pbd::player_volume::mute();
			engine.game_overlay.audio_muted = true;
		}
		match.lobby.selection_audio_muted = true;
	}
	else if (!selecting && match.lobby.selection_audio_muted)
	{
		match.lobby.selection_audio_muted = false;
		if (engine.game_overlay.audio_muted)
		{
			pbd::player_volume::restore();
			engine.game_overlay.audio_muted = false;
		}
	}
}

// What the in-game select's countdowns read at a local sample: the flow scene and BOTH select records (the same view on both
// PCs at the same menu boundary). Read-only; a battle scene needs no record.
pbd::select_timer::view pbd::session_runtime::lobby_session::select_view(pbd::hidden_selection::selection_pass& selection)
{
	pbd::select_timer::view out;
	const auto& segment = engine.session.segments;
	if (!segment.last_scene_valid)
		return out;
	const auto scene = segment.last_scene[0];
	out.scene = scene;
	if (pbd::supported_game::battle_scene(scene))
	{
		out.verified = true;
		return out;
	}
	const auto left = selection.get(0), right = selection.get(1);
	if (!left || !right || left->scene != scene || right->scene != scene)
		return out;
	out.vs_mode = left->mode == pbd::supported_game::versus_mode && left->subscene == pbd::supported_game::scene::nothing_pending &&
	              left->grid_mode == pbd::game_address::fighter_grid;
	for (u32 role = 0; role < 2; ++role)
	{
		const auto& record = role ? *right : *left;
		out.state[role] = record.state;
		out.handicap[role] = record.handicap;
		if (record.state == pbd::select_timer::state_stage)
		{
			out.stage_open = true;
			out.stage_owner = record.stage_owner;
		}
	}
	out.verified = true;
	return out;
}

bool pbd::session_runtime::lobby_session::start_set()
{
	if (match.lobby.set && !match.lobby.start_attempted)
	{
		match.lobby.start_attempted = true;
		if (match.peer.link.auth.can_learn() && match.peer.link.auth_set_id != match.lobby.channel->identity().set_id)
		{
			match.lobby.set->refuse("peer_auth_set_mismatch", "The private authentication belongs to another set.");
			end_at_guard("peer_auth_set_mismatch", guard_record::detail);
			engine.release_callback();
			return true;
		}
		pbd::lobby_set::clean_start clean;
		u32 counter = 0;
		prepare_clean_start(clean, counter);
		if (accept_selection())
			return true;
		const auto& manifest = match.lobby.channel->identity();
		if (match.lobby.preselect)
		{
			pbd::rematch::options rules;
			clean.direct_start = true;
			const bool accepted =
				pbd::rematch::capture_options(ppu, rules, true) && rules.rounds == manifest.rounds_per_game &&
				match.lobby.rematch.arm_start({{manifest.left.row, manifest.right.row}, manifest.stage_id}, rules, engine.generation, engine.next_index);
			if (!accepted)
			{
				match.lobby.set->refuse("direct_start_unverified", "The agreed lobby fighters or rules are unavailable in this game.");
				end_at_guard("direct_start_unverified", guard_record::detail);
				engine.release_callback();
				return true;
			}
		}
		// Otherwise the players choose in the game: from this clean character-select origin their own input reaches the stock
		// select, and the game's applied picks are read at the first round intro.
		if (!match.lobby.set->begin(engine.next_index, counter, std::move(clean)))
		{
			end_at_guard("lobby_set_start_refused", guard_record::detail);
			engine.release_callback();
			return true;
		}
		if (match.lobby.preselect)
			pbd::game_overlay::publish(pbd::game_overlay::selection_card(engine.game_overlay.panel));
		else if (!match.lobby.select_timer ||
				 !match.lobby.select_timer->begin(manifest.selection.character_seconds, manifest.selection.stage_seconds, match.peer.role))
		{
			match.lobby.set->refuse("selection_timer_unavailable", "The in-game selection countdowns could not be armed.");
			end_at_guard("selection_timer_unavailable", guard_record::detail);
			engine.release_callback();
			return true;
		}
		else
			pbd_session_log.notice("Lobby set: in-game selection from boundary %u (character %u s, stage %u s).",
				engine.next_index, manifest.selection.character_seconds, manifest.selection.stage_seconds);
	}
	return false;
}
