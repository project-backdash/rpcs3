#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

void pbd::session_runtime::boundary::prepare_lobby_clean_start(pbd::lobby_set::clean_start& clean, u32& counter)
{
	std::array<be_t<u32>, 2> scene{};
	const auto identity = Emu.PBDGetCheckpointBootIdentity();
	clean.seed = engine.session.seed;
	clean.generation = engine.generation;
	clean.title_id = Emu.GetTitleID();
	clean.require_round_state = true;
	if (const auto* early = pbd::configuration::current().find("PBD_SPECTATOR_FROM_START"))
		clean.publish_from_start = std::string_view(early) == "1";
	if (match.lobby.match_spectator_from_start)
		clean.publish_from_start = *match.lobby.match_spectator_from_start;
	clean.start_skip = engine.session.start_skip;
	clean.exit_gate = engine.session.gate.enabled;
	clean.phase_delay = match.peer.phase_delay;
	clean.keyed_draws = pbd::fn_hook::keyed_draws_enabled();
	clean.ban_jinpachi = pbd::character_rule::banned(engine.generation);
	clean.battle_clock_version = engine.battle_clock.version;
	clean.menu_hash_mask = engine.session.menu_hash_mask;
	clean.throw_break = engine.throw_break.recorded();
	if (identity)
		clean.checkpoint_sha256 = identity->sha256;
	if (const auto* recipe = pbd::configuration::current().find("PBD_MATCH_REPLAY_RECIPE_SHA256"))
		clean.recipe_sha256 = recipe;
	clean.verified = identity && identity->emulation_generation == engine.generation && replay_sha256_text(identity->sha256) &&
	                 replay_sha256_text(clean.recipe_sha256) && engine.next_index == engine.start_index && !engine.session.matches &&
	                 clean.title_id == pbd::supported_game::title_id &&
	                 vm::try_access(pbd::supported_game::scene_address, scene.data(), sizeof(scene), false) &&
	                 scene[0] == 3u && scene[1] == 44u && read_word(pbd::supported_game::frame_counter, counter) &&
	                 counter == (0x80000000u | (engine.session.seed & 0x00ffffffu)) && engine.session.generator_syncs && engine.session.random_panel_syncs;
}

bool pbd::session_runtime::boundary::accept_lobby_selection()
{
	// Fixed picks use the authenticated stock resource setters, checked before their first native call.
	// The in-game countdowns and repicks also need the stock select's tables.
	if (match.lobby.preselect)
		return false;
	if (!pbd::hidden_selection::pinned_binary())
	{
		match.lobby.set->refuse("selection_binary_mismatch", "This game binary has no verified lobby selection driver.");
		finish(guard_failed);
		engine.in_callback.store(false);
		return true;
	}
	std::string selection_refusal;
	auto tables = pbd::hidden_selection::read_native_tables(&selection_refusal);
	if (!tables)
	{
		match.lobby.set->refuse("selection_table_unverified", "Native selection table refusal: " + selection_refusal);
		finish(guard_failed);
		engine.in_callback.store(false);
		return true;
	}
	if (engine.game_overlay.panel.visible)
	{
		match.lobby.set->refuse("selection_menu_visible", "A visible game menu owns the native selection input.");
		finish(guard_failed);
		engine.in_callback.store(false);
		return true;
	}

	return false;
}
