// The lobby at the boundary: its commands, the VS cards and set notices, the session wait and its Leave, the
// selection's sound and timer, and the start of a lobby set.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/emulator/match/pbd_lobby_command_steps.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

void pbd::session_runtime::boundary::lobby_poll_command()
{
	if (match.lobby.channel && match.lobby.channel->output_failed())
	{
		finish(output_failed);
		return;
	}
	if (!match.lobby.set || !match.lobby.set->healthy())
		return;
	if (match.lobby.set->complete())
	{
		// Local sealing proves neither delivery of our last segment nor the other result. Keep authenticated
		// menu retransmits alive until show_post_set acknowledges the service's agreement of both results.
		const auto sealed = match.lobby.set->sealed_game();
		if (sealed && sealed->terminal)
			match.peer.link.terminal_idle.store(true, std::memory_order_release);
	}
	if (match.lobby.pending_command)
		return;
	const auto now = session_clock::now();
	if (now < match.lobby.next_poll)
		return;
	match.lobby.next_poll = now + std::chrono::milliseconds(8);
	pbd::stall_metrics::scope measure_command("set_command_read", engine.next_index, 0, true, 200'000);
	auto parsed = match.lobby.channel->next_command(match.lobby.channel->identity().game_number);
	if (!parsed.value)
	{
		if (parsed.error != "unavailable")
		{
			pbd_session_log.error("Lobby command failed: %s", parsed.error);
			match.lobby.set->refuse("invalid_command", "The lobby command could not be verified.");
			finish(guard_failed);
		}
		return;
	}
	using pbd::set_channel::command_kind;
	const auto& command = *parsed.value;
	// The next set against the same opponent continues like the next game: same session, seed, options and delay, new
	// set identity and score.
	const bool next_set = command.kind == command_kind::next_set;
	if (command.kind == command_kind::continue_game || next_set)
	{
		lobby_ignored_fields(command);
		lobby_command_steps{*this, command, next_set}.run();
		return;
	}
	if (command.kind == command_kind::stream_status)
	{
		if (!match.lobby.set->apply_stream_status(command))
			finish(guard_failed);
		return;
	}
	if (command.kind == command_kind::chat_overlay || command.kind == command_kind::vs_cards || command.kind == command_kind::rank_stakes)
	{
		lobby_display_command(command);
		return;
	}
	if ((command.kind == command_kind::show_post_set || command.kind == command_kind::choice_rejected) && !match.lobby.set->complete())
	{
		match.lobby.set->refuse("post_set_before_result", "The native game result must be confirmed before showing post-set choices.");
		finish(guard_failed);
		return;
	}
	// The PBD-MENU-1 file remains the only visible controller surface. Its snapshot is applied before this JSON ACK: the one
	// already shown, when it was read before its command, or a newer one.
	if (const auto now = pbd::lobby_set::take_menu_command(std::move(*parsed.value), engine.game_overlay.panel, match.lobby.pending_command,
			match.lobby.menu_generation))
	{
		pbd_session_log.notice("Lobby command %llu applied by in-game menu generation %llu, read before the command.",
			static_cast<unsigned long long>(now->serial), static_cast<unsigned long long>(engine.game_overlay.panel.generation));
		lobby_menu_command(*now);
	}
}

// A show_post_set, choice_rejected or end_set whose panel has been applied (pbd::lobby_set::take_menu_command and
// menu_panel_applied): acknowledged, and an end_set ends the session.
void pbd::session_runtime::boundary::lobby_menu_command(const pbd::set_channel::command& command)
{
	using pbd::set_channel::command_kind;
	// The lobby ended the set (completed, a player left, the service was lost, a disputed result): the session ends as
	// lobby_set_ended, which the launcher shows as a neutral end, never as either player stopping it.
	if (command.kind == command_kind::end_set)
	{
		pbd_session_log.warning("Lobby set ended by the lobby (%s): the session ends as lobby_set_ended.", command.reason);
		// Fade this session to black while the launcher takes over.
		const auto now = std::chrono::steady_clock::now().time_since_epoch();
		pbd::set_notices::hand_off(engine.generation, static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count()));
		finish(lobby_set_ended);
	}
	if (!match.lobby.channel->acknowledge(command))
	{
		finish(guard_failed);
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
bool pbd::session_runtime::boundary::lobby_wait_end()
{
	if (!engine.active.load())
		return true;
	if (match.lobby.channel && match.lobby.channel->output_failed())
	{
		finish(output_failed);
		return true;
	}
	if (!match.lobby.channel || !match.lobby.set || !match.lobby.set->healthy())
		return false;
	const auto now = session_clock::now();
	if (now < match.lobby.next_poll)
		return false;
	match.lobby.next_poll = now + std::chrono::milliseconds(8);
	return pbd::lobby_set::poll_wait_commands(*match.lobby.channel, match.lobby.pending_command, [&](const pbd::set_channel::command& command)
		{
			if (command.kind == pbd::set_channel::command_kind::stream_status)
			{
				if (!match.lobby.set->apply_stream_status(command))
					finish(guard_failed);
			}
			else
				lobby_display_command(command);
			return engine.active.load();
		},
		[&](const pbd::set_channel::command& command)
		{
			lobby_menu_command(command);
		},
		[&](const std::string& error)
		{
			pbd_session_log.error("Lobby command failed while waiting: %s", error);
			match.lobby.set->refuse("invalid_command", "The lobby command could not be verified.");
			finish(guard_failed);
		});
}

// Names the first command with an invalid optional display field, and PLAYER DATA records apart, so a launcher mistake
// is found.
void pbd::session_runtime::boundary::lobby_ignored_fields(const pbd::set_channel::command& command)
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
// the PLAYER DATA records.
void pbd::session_runtime::boundary::lobby_display_command(const pbd::set_channel::command& command)
{
	using pbd::set_channel::command_kind;
	lobby_ignored_fields(command);
	if (command.kind == command_kind::rank_stakes)
	{
		// Stakes and placement counts show from the next fresh boundary; a named record shows from the next barrier
		// both PCs reach with it.
		match.lobby.rank_stakes = command.stakes;
		match.lobby.placements = command.placements;
		match.lobby.channel->hold_records(command);
		if (!match.lobby.channel->acknowledge(command))
			finish(output_failed);
		return;
	}
	if (command.kind == command_kind::chat_overlay)
	{
		std::vector<pbd::corner_chat::message> additions;
		additions.reserve(command.additions.items.size());
		for (const auto& item : command.additions.items)
		{
			const auto* name = item.find("authorName");
			const auto* text = item.find("text");
			additions.push_back({item.find("messageId")->text, name ? name->text : std::string{},
				text && text->kind == pbd::set_channel::json_kind::string ? text->text : std::string{}});
		}
		// Drawing owns an immutable host snapshot only. A command is acknowledged after that snapshot is applied.
		if (!pbd::corner_chat::publish(static_cast<u64>(Emu.GetEmulationIdentifier()), command.visible, additions))
		{
			pbd_session_log.warning("The lobby chat could not be displayed; the match continues.");
			pbd::corner_chat::clear();
		}
		if (!match.lobby.channel->acknowledge(command))
		{
			pbd::corner_chat::clear();
			finish(output_failed);
		}
		return;
	}
	// Card visibility takes effect at the next fresh boundary; mode and fighter captions also feed the set notices.
	// Language and region remain parsed for wire compatibility.
	match.lobby.vs_mode = command.mode;
	match.lobby.vs_characters = command.characters;
	match.lobby.vs_cards_on = command.visible;
	// A set's start in a game held ready since before the launcher finished the notices' pictures.
	if (const auto art = pbd::notice_art::retry(std::chrono::steady_clock::now()))
		pbd_session_log.notice("Notice pictures: %u of %u read on a later look.", art->found, pbd::notice_art::picture_count);
	if (!command.visible)
		pbd::vs_cards::hide(engine.generation);
	if (!match.lobby.channel->acknowledge(command))
		finish(output_failed);
}

// Composes the VS cards for this fresh boundary. Display only, and never in a re-execution.
void pbd::session_runtime::boundary::publish_vs_cards(u32 scene)
{
	if (!match.lobby.channel || !match.lobby.vs_cards_on)
		return;
	// Outside the VS screens only the boundary that leaves them publishes (the hidden cards); a fight's boundaries cost nothing.
	const bool vs = pbd::vs_cards::vs_scene(scene);
	if (!vs && !match.lobby.vs_cards_shown)
		return;
	match.lobby.vs_cards_shown = vs;
	const auto& identity = match.lobby.channel->identity();
	const auto notices = pbd::set_notices::load();
	pbd::vs_cards::set_view set;
	set.names = {identity.left.name, identity.right.name};
	set.characters = match.lobby.vs_characters;
	if (notices.active && notices.generation == engine.generation)
		set.plates = {notices.sides[0].shown, notices.sides[1].shown};
	set.local = identity.local_side == pbd::set_channel::side::left ? 0u : 1u;
	set.game_number = identity.game_number;
	set.first_to = identity.first_to_games;
	set.games = pbd::rank_stakes::score{identity.games.left, identity.games.right};
	if (match.lobby.vs_mode == pbd::set_channel::card_mode::ranked)
		set.stakes = match.lobby.rank_stakes;
	pbd::vs_cards::publish(engine.generation, pbd::vs_cards::compose(set, scene));
}

// Publish notices from fresh live-boundary observations without changing guest memory.
// See docs/design/lobby-presentation.md.
void pbd::session_runtime::boundary::publish_set_notices(u32 scene)
{
	if (!match.lobby.channel)
		return;
	pbd::set_notices::set_view set;
	u32 pending = ~0u;
	const bool fight = scene == 16u || scene == 17u;
	if (!fight || !read_word(game_address::pending_phase, pending))
		pending = ~0u;
	set.now = pbd::set_notices::screen_of(scene, pending);
	set.intro_side = pbd::set_notices::intro_side_of(scene, pending);
	if (set.now == pbd::set_notices::screen::knockout)
		for (u32 side = 0; side < 2; ++side)
		{
			u32 change = 0;
			set.promoted[side] = read_word(pbd::game_profile::change_address(side), change) && change == pbd::game_profile::change_promoted;
		}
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
	set.characters = match.lobby.vs_characters;
	set.ranks = profile_steps{engine, match, spectator}.with_kept_promotions({identity.left.rank, identity.right.rank});
	set.rank_profiles = identity.rank_profiles;
	set.placements = match.lobby.placements;
	set.local = identity.local_side == pbd::set_channel::side::left ? 0u : 1u;
	set.game_number = identity.game_number;
	set.first_to = identity.first_to_games;
	set.games = {identity.games.left, identity.games.right};
	set.replay = match.lobby.game_replay;
	set.stakes = match.lobby.rank_stakes;
	if (pbd::rank_screens::configured().screens)
		set.game_stakes = pbd::rank_screens::armed().stake;
	set.first_intro = !match.lobby.fight_seen;
	u32 mode = 0, players = 0, humans = 0;
	if (fight && read_word(pbd::supported_game::game_mode_address, mode) && read_word(game_address::player_count, players) && read_word(game_address::human_mask, humans))
		set.plate_drawn = {pbd::game_profile::plate_drawn(mode, players, humans, 0), pbd::game_profile::plate_drawn(mode, players, humans, 1)};
	pbd::set_notices::publish(engine.generation, pbd::set_notices::compose(set));
}

// The launcher's panel for the overlay: behind the loading cover while the lobby's hidden selection or direct load runs, up to
// this game's first VS frame, where the cover lifts so the stock VS screen and the cards over it show.
void pbd::session_runtime::boundary::publish_game_overlay()
{
	const bool loading = (match.lobby.preselect && !match.lobby.battle_seen) || (match.lobby.selection && match.lobby.selection->hidden()) ||
	                     match.lobby.rematch.straight_to_vs();
	pbd::game_overlay::publish(loading && !match.lobby.vs_seen ? pbd::game_overlay::selection_card(engine.game_overlay.panel) : engine.game_overlay.panel);
}

// The Leave on the "Waiting for <name>'s game to load..." box (pbd::session_wait): a two-PC session offers it, a lobby set's
// ends the set with no result, any other session's ends the session.
pbd::session_wait::leave_kind pbd::session_runtime::boundary::session_wait_leave()
{
	if (!engine.session.enabled || !match.peer.enabled)
		return pbd::session_wait::leave_kind::none;
	return match.lobby.set ? pbd::session_wait::leave_kind::set : pbd::session_wait::leave_kind::session;
}

// The player left a wait held for the other PC: a lobby set writes leave peer_wait, which never costs the seat, and the
// session ends as user_stopped.
void pbd::session_runtime::boundary::leave_session_wait(u32 boundary)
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
void pbd::session_runtime::boundary::lobby_selection_audio()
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
pbd::select_timer::view pbd::session_runtime::boundary::select_view()
{
	pbd::select_timer::view out;
	u32 scene = 0;
	if (!read_word(pbd::supported_game::scene_address, scene))
		return out;
	out.scene = scene;
	if (pbd::supported_game::battle_scene(scene))
	{
		out.verified = true;
		return out;
	}
	const auto left = pbd::hidden_selection::read_native_observation(0), right = pbd::hidden_selection::read_native_observation(1);
	if (!left || !right || !left->verified || !right->verified || left->scene != scene || right->scene != scene)
		return out;
	out.vs_mode = left->mode == 4 && left->subscene == 44 && left->grid_mode == 1;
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

bool pbd::session_runtime::boundary::lobby_set_start()
{
	if (match.lobby.set && pc == pcs[0] && !engine.update_active && !engine.reexecution.active && !match.lobby.start_attempted)
	{
		match.lobby.start_attempted = true;
		if (match.peer.link.auth.can_learn() && match.peer.link.auth_set_id != match.lobby.channel->identity().set_id)
		{
			match.lobby.set->refuse("peer_auth_set_mismatch", "The private authentication belongs to another set.");
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
		pbd::lobby_set::clean_start clean;
		u32 counter = 0;
		prepare_lobby_clean_start(clean, counter);
		if (accept_lobby_selection())
			return true;
		const auto& manifest = match.lobby.channel->identity();
		if (match.lobby.preselect)
		{
			pbd::rematch::options rules;
			clean.direct_start = true;
			clean.selection_accepted = pbd::rematch::capture_options(ppu, rules, true) && rules.rounds == manifest.rounds_per_game &&
			                           match.lobby.rematch.arm_start({{manifest.left.row, manifest.right.row}, manifest.stage_id}, rules, engine.generation, engine.next_index);
			if (!clean.selection_accepted)
			{
				match.lobby.set->refuse("direct_start_unverified", "The agreed lobby fighters or rules are unavailable in this game.");
				finish(guard_failed);
				engine.in_callback.store(false);
				return true;
			}
		}
		// In-game selection: from this clean character-select origin the players' own input reaches the stock select, and
		// the game's applied picks are read at the first round intro.
		else
			clean.selection_accepted = true;
		if (!match.lobby.set->begin(engine.next_index, counter, std::move(clean)))
		{
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
		if (match.lobby.preselect)
			pbd::game_overlay::publish(pbd::game_overlay::selection_card(engine.game_overlay.panel));
		else if (!match.lobby.select_timer || !match.lobby.select_timer->begin(manifest.selection.character_seconds, manifest.selection.stage_seconds, match.peer.role))
		{
			match.lobby.set->refuse("selection_timer_unavailable", "The in-game selection countdowns could not be armed.");
			finish(guard_failed);
			engine.in_callback.store(false);
			return true;
		}
		else
			pbd_session_log.notice("Lobby set: in-game selection from boundary %u (character %u s, stage %u s).",
				engine.next_index, manifest.selection.character_seconds, manifest.selection.stage_seconds);
	}
	return false;
}
