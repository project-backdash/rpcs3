// practice_controls_at() and its first steps: the frame's pause and history, the requested reset, and the pause
// menu's native calls.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"

using namespace pbd::session_runtime;

replay_control_result pbd::session_runtime::boundary::practice_controls_at(u32 index)
{
	bool restored = false;
	practice_control_steps steps{*this, index, restored};
	// The launcher's End ends Practice as Exit Practice does, keeping memory and then closing the game.
	if ((index % 16 == 0 || engine.session.pending_end == user_stopped) && engine.stop_file.written())
	{
		steps.leave();
		finish(user_stopped);
		return replay_control_result::stopped;
	}
	if (const auto opening = steps.opening_request())
		return *opening;
	if (const auto load = steps.observe_stage_load())
		return *load;
	steps.observe_frame();
	steps.practice.dummy.stop_full_take(index);
	steps.read_pad();
	if (end_failed_restore())
		return replay_control_result::stopped;
	// Offense with a Movement: the dummy moves on its own, all the time or after the counted contacts; a chosen Dummy
	// Action plays instead.
	if (!restored)
		steps.offense_begin(index);
	steps.publish();
	if (restored)
		return replay_control_result::restored;
	if (const auto result = steps.apply_reset())
		return *result;
	bool guest_called = false;
	if (const auto stopped = steps.native_calls(guest_called))
		return *stopped;
	// The title's routines invoked above run inside this boundary, before the frame. A counter one of them moved is
	// not a frame that ran: read as one, the open menu would ask for the pause again and that START would resume it.
	if (guest_called)
		practice.left_boundary(read_practice_pause());
	steps.report_walls();
	steps.lesson_boundary();
	steps.update_dummy_moves();
	if (practice.dummy.audio_muted)
	{
		pbd::player_volume::restore();
		practice.dummy.audio_muted = false;
	}
	if (pbd_emulation_stopping(ppu) || engine.session.pending_end == user_stopped)
		return replay_control_result::stopped;
	return replay_control_result::go;
}

// Practice's own select scenes (from mode_init to the character select): a line whenever either side's select
// record or the stage list changes. A tool that drives these screens reads the scene, and the stage object that appears
// while a side is on the stage list.
void pbd::session_runtime::practice_control_steps::log_select(u32 index)
{
	namespace scenes = pbd::supported_game::scene;
	u32 scene = 0, subscene = 0, mode = 0;
	if (!read_word(pbd::supported_game::scene_address, scene) || scene < scenes::mode_init || scene > scenes::character_select ||
		!read_word(pbd::supported_game::game_mode_address, mode) || mode != pbd::supported_game::practice_mode ||
		!read_word(pbd::supported_game::subscene_address, subscene))
		return;
	u32 grid_mode = umax, unlock_high = 0, unlock_low = 0;
	read_word(game_address::select_grid_mode, grid_mode);
	read_word(game_address::character_unlocks, unlock_high);
	read_word(game_address::character_unlocks + 4, unlock_low);
	pbd::json::object_writer probe;
	probe.integer("scene", scene)
		.integer("subscene", subscene)
		.integer("mode", mode)
		.integer("grid_mode", grid_mode)
		.hex("unlock", u64{unlock_high} << 32 | unlock_low);
	std::string records = "[";
	bool stage_list = false;
	for (u32 side = 0; side < 2; ++side)
	{
		const u32 base = game_address::select_record(side);
		u32 state_word = umax, cursor = umax, character = umax, chosen = umax;
		// The state and the pad are the first and last bytes of one big-endian word.
		static_assert(game_address::select_pad == game_address::select_state + 3);
		read_word(base + game_address::select_state, state_word);
		read_word(base + game_address::select_cursor, cursor);
		read_word(base + game_address::select_base_character, character);
		read_word(base + game_address::select_committed_row, chosen);
		const u32 state = state_word >> 24, port = state_word & 0xff;
		stage_list = stage_list || state == game_address::select_state_stage_list;
		if (side)
			records += ',';
		records += pbd::json::object_writer{}
		               .integer("state", state)
		               .integer("port", port)
		               .integer("cursor", cursor)
		               .integer("character", character)
		               .integer("row", chosen)
		               .text();
	}
	probe.value("records", records + ']');
	if (stage_list)
	{
		u32 owner = umax, cursor = umax, list = umax, fresh = umax, old = umax;
		read_word(game_address::select_stage_owner, owner);
		read_word(game_address::select_stage_cursor, cursor);
		read_word(game_address::select_stage_mode, list);
		read_word(game_address::select_new_stage_count, fresh);
		read_word(game_address::select_old_stage_count, old);
		probe.value("stage", pbd::json::object_writer{}
								 .integer("owner", owner)
								 .integer("cursor", cursor)
								 .integer("list", list)
								 .integer("new", fresh)
								 .integer("old", old)
								 .text());
	}
	if (auto record = probe.text(); record != practice.selection_state_record)
	{
		practice.dummy.log(practice_row("practice_select_probe", index)
				.fields(probe)
				.line());
		practice.selection_state_record = std::move(record);
	}
}

void pbd::session_runtime::practice_control_steps::trace_pad(u16 host, u16 pad, u16 pressed)
{
	if (!practice.quiet && (host != practice.host_pad_prev || pad != practice.dummy.pad_prev))
		practice.dummy.log(pbd::practice::pad::trace({index, host, pad, pressed, static_cast<u32>(practice.dummy.state),
			practice.menu.open, pbd::practice::input_claim().load(std::memory_order_acquire), run.overlay.claim,
			practice.dummy.ignore_until_release, run.ignore_pad_until_release,
			replays.playback.takeover.keyframe.valid, run.in_match}));
	practice.host_pad_prev = host;
}

void pbd::session_runtime::practice_control_steps::log_health()
{
	if (session_clock::now() < practice.health_next || practice.quiet)
		return;
	practice.health_next = session_clock::now() + std::chrono::seconds(1);
	const auto observed = read_practice_pause();
	u32 mode = 0, battle_counter = 0;
	read_word(pbd::supported_game::game_mode_address, mode);
	read_word(battle_counter_addresses[battle_counter::inputs_used], battle_counter);
	practice.dummy.log(practice_row("practice_health", index)
			.integer("pause_word", observed.paused ? 1u : 0u)
			.boolean("pause_read", observed.valid)
			.integer("session_mode", mode)
			.integer("native_pause_state", observed.blocked)
			.integer("native_pause_request", observed.request)
			.integer("native_menu_state", observed.menu)
			.integer("practice_counter", observed.counter)
			.integer("battle_counter", battle_counter)
			.boolean("in_match", run.in_match)
			.integer("menu_page", practice.menu.page)
			.integer("dummy_state", static_cast<u32>(practice.dummy.state))
			.integer("dummy_pending_frames", static_cast<u32>(practice.dummy.pending.words.size()))
			.integer("input_leaks", practice.input_leaks)
			.integer_array("history", std::array{practice.view.inputs[0].count, practice.view.inputs[1].count})
			.line());
}

// Ends Practice: keeps what its memory holds, closes the menu and the game.
void pbd::session_runtime::practice_control_steps::leave()
{
	pending_end = user_stopped;
	if (practice_memory)
		store().save();
	pause_menu().close_panel();
	close_practice_game();
}

// Runs the calls into the game that Practice's menu has queued, its sounds before its one request, while the game stands in the
// pause Practice asked for. guest_called tells whether any ran. Stops the run when a stage load began and could not go on.
std::optional<replay_control_result> pbd::session_runtime::practice_control_steps::native_calls(bool& guest_called)
{
	const bool owned = practice.menu.open || practice.dummy.state == dummy_state::confirm ||
	                   practice.dummy.ignore_until_release || practice.pause.resume_native || store().holds_pause();
	return game_call_runner{practice.native, pause_menu(), ppu}.run(owned, guest_called);
}

// The dummy's row in the game's table of characters and costumes. The dummy is always the second fighter, because Practice is
// requested for the first pad (pbd_boot_dispatch.cpp).
std::optional<u32> pbd::session_runtime::dummy_row()
{
	u32 row = 0;
	if (!read_word(game_address::selected_rows[1], row) || row > practice_store::max_character_row)
		return std::nullopt;
	return row;
}

// The current game option values, or nothing while unreadable; routed Dummy Action reads as the player's own, Random
// Counter Hit as Off.
std::optional<std::array<u32, pbd::practice::game_option_count>> pbd::session_runtime::read_game_options(
	const practice_native_state& game, const practice_state::reactions_state& reactions)
{
	const auto native = pbd::practice::native::inspect(true);
	if (!native.practice)
		return std::nullopt;
	std::array<u32, pbd::practice::game_option_count> values{};
	for (u32 i = 0; i < values.size(); ++i)
		if (!read_word(native.practice + game_address::practice_option::committed[i], values[i]) || values[i] > pbd::practice::game_option_maximum[i])
			return std::nullopt;
	if (game.route.controlled && values[0] == game.route.written[0])
		values[0] = game.route.action[0];
	if (reactions.counter_hit.random)
		values[1] = 0;
	return values;
}
