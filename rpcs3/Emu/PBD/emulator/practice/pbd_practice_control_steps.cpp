// practice_controls_at() and its first steps: the frame's pause and history, the requested reset, and the pause
// menu's native calls, walls, restart and panel.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/practice/pbd_practice_frames.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/emulator/practice/pbd_practice_paint.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace category = pbd::practice::categories;

replay_control_result pbd::session_runtime::boundary::practice_controls_at(u32 index)
{
	bool restored = false;
	practice_control_steps steps{practice_steps{*this}, index, restored};
	// The launcher's End ends Practice as Exit Practice does, keeping memory and then closing the game.
	if (!engine.stop_file.empty() && (index % 16 == 0 || engine.session.pending_end == user_stopped) && fs::is_file(engine.stop_file))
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
	steps.scripted_recording();
	steps.read_pad();
	// Offense with a Movement: the dummy moves on its own, all the time or after the counted contacts; a chosen Dummy
	// Action plays instead.
	if (!restored)
		steps.practice_offense_begin(index);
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
	{
		const auto after = read_practice_pause();
		practice.boundary_counter_valid = after.valid;
		practice.boundary_counter = after.counter;
	}
	steps.practice_wall_report();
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

void pbd::session_runtime::practice_steps::log_practice_select(u32 index)
{
	// Practice's own select scenes (mode 10, scenes 1-3): a line whenever either select record (0x78 bytes per side) or
	// the stage list changes, to map the flow from state 3 to the stage list (13).
	if (u32 select_scene = 0, select_subscene = 0, select_mode = 0; read_word(pbd::supported_game::scene_address, select_scene) && select_scene >= 1 && select_scene <= 3 &&
																	read_word(pbd::supported_game::game_mode_address, select_mode) && select_mode == 10 && read_word(pbd::supported_game::subscene_address, select_subscene))
	{
		u32 grid_mode = umax, unlock_high = 0, unlock_low = 0;
		read_word(game_address::select_grid_mode, grid_mode);
		read_word(game_address::character_unlocks, unlock_high);
		read_word(game_address::character_unlocks + 4, unlock_low);
		std::string line = fmt::format("\"scene\":%u,\"subscene\":%u,\"mode\":%u,\"grid_mode\":%u,\"unlock\":\"%08x%08x\",\"records\":[",
			select_scene, select_subscene, select_mode, grid_mode, unlock_high, unlock_low);
		bool stage_list = false;
		for (u32 side = 0; side < 2; ++side)
		{
			const u32 base = game_address::select_record(side);
			u32 states = umax, cursor = umax, character = umax, chosen = umax;
			read_word(base + 0x20, states);
			read_word(base, cursor);
			read_word(base + 8, character);
			read_word(base + 0x48, chosen);
			stage_list = stage_list || (states >> 24) == 13;
			line += fmt::format("%s{\"state\":%u,\"b21\":%u,\"b22\":%u,\"port\":%u,\"cursor\":%u,\"character\":%u,\"row\":%u}",
				side ? "," : "", states >> 24, (states >> 16) & 0xff, (states >> 8) & 0xff, states & 0xff, cursor, character, chosen);
		}
		line += "]";
		if (stage_list)
		{
			u32 owner = umax, cursor = umax, list = umax, fresh = umax, old = umax;
			read_word(game_address::select_grid + 0xf0, owner);
			read_word(game_address::select_grid + 0xfc, cursor);
			read_word(game_address::select_grid + 0x104, list);
			read_word(game_address::select_grid + 0x110, fresh);
			read_word(game_address::select_grid + 0x114, old);
			line += fmt::format(",\"stage\":{\"owner\":%u,\"cursor\":%u,\"list\":%u,\"new\":%u,\"old\":%u}", owner, cursor, list, fresh, old);
		}
		if (line != practice.selection_state_record)
		{
			practice_dummy_log(fmt::format("{\"type\":\"practice_select_probe\",\"boundary\":%u,%s}\n", index, line));
			practice.selection_state_record = std::move(line);
		}
	}
}

void pbd::session_runtime::practice_control_steps::trace_pad(u16 host, u16 pad, u16 pressed)
{
	if (!practice.rewind_quiet && (host != practice.host_pad_prev || pad != practice.dummy.pad_prev))
		practice_dummy_log(pbd::practice::pad::trace({index, host, pad, pressed, static_cast<u32>(practice.dummy.state),
			practice.menu.open, pbd::practice::input_claim().load(std::memory_order_acquire), engine.game_overlay.claim,
			practice.dummy.ignore_until_release, playback.takeover.ignore_pad_until_release,
			playback.takeover.keyframe.valid, engine.session.in_match}));
	practice.host_pad_prev = host;
}

void pbd::session_runtime::practice_control_steps::log_health()
{
	if (session_clock::now() < practice.health_next || practice.rewind_quiet)
		return;
	practice.health_next = session_clock::now() + std::chrono::seconds(1);
	const auto observed = read_practice_pause();
	u32 mode = 0, battle_counter = 0;
	read_word(pbd::supported_game::game_mode_address, mode);
	read_word(battle_counter_addresses[1], battle_counter);
	practice_dummy_log(fmt::format("{\"type\":\"practice_health\",\"boundary\":%u,\"pause_word\":%u,\"pause_read\":%s,\"session_mode\":%u,\"native_pause_state\":%u,\"native_pause_request\":%u,\"native_menu_state\":%u,\"practice_counter\":%u,\"battle_counter\":%u,\"in_match\":%s,\"menu_page\":%u,\"dummy_state\":%u,\"dummy_pending_frames\":%u,\"input_leaks\":%u,\"frame_advantage\":\"Unknown\",\"hit_block\":\"Unknown\",\"history\":[%u,%u]}\n",
		index, observed.paused ? 1u : 0u, json_bool(observed.valid), mode, observed.blocked, observed.request, observed.menu, observed.counter,
		battle_counter, json_bool(engine.session.in_match), practice.menu.page, static_cast<u32>(practice.dummy.state), static_cast<u32>(practice.dummy.pending.words.size()), practice.input_leaks,
		practice.view.inputs[0].count, practice.view.inputs[1].count));
}

void pbd::session_runtime::practice_control_steps::close_panel()
{
	if (practice.menu.open)
		practice_dummy_log(fmt::format("{\"type\":\"practice_menu_close\",\"boundary\":%u,\"page\":%u}\n", index, practice.menu.page));
	practice.menu.open = false;
	practice.menu.by_escape = false;
	practice.menu.dropdown_open = false;
	if (practice_memory)
		practice_memory->set_editor.reset();
	// A move list still open when the menu closes another way keeps nothing: only Circle keeps its moves.
	practice.menu.move_list = {};
	practice.menu.confirm = pbd::practice::confirm_kind::none;
	practice.view.native_menu = false;
	pbd::practice::input_claim().store(true, std::memory_order_release);
	practice.dummy.ignore_until_release = true;
	pbd::game_overlay::publish({});
}

void pbd::session_runtime::practice_control_steps::resume_native()
{
	close_panel();
	// Close the game's pause menu with an ordinary START press before handing the controller to the dummy. A resume
	// already in flight is that press; a second one would pause the game again.
	if (practice.pause.resume_watch.in_flight())
		return;
	practice.pause.resume_watch.clear();
	practice.pause.resume_native = practice.native.paused;
	practice.pause.resume_injected = false;
}

void pbd::session_runtime::practice_control_steps::leave()
{
	engine.session.pending_end = user_stopped;
	if (practice_memory)
		memory_save();
	close_panel();
	Emu.CallFromMainThread([]()
		{
			Emu.Kill(true, false);
		});
}

// Runs Practice's queued native calls at the guarded boundary while the pause is Practice's; a memory restore is
// silent. Stops the run when a partial stage load cannot complete.
std::optional<replay_control_result> pbd::session_runtime::practice_control_steps::native_calls(bool& guest_called)
{
	const auto sound_owner = pbd::practice::native::inspect(practice.menu.open || practice.dummy.state == dummy_state::confirm ||
															practice.dummy.ignore_until_release || practice.pause.resume_native ||
															practice_memory_pause());
	if (!practice.sounds.empty() && (!sound_owner.practice || !sound_owner.owned ||
										practice.sounds.front().generation != sound_owner.generation ||
										(!sound_owner.pause_acknowledged && !practice.pause.requested)))
	{
		practice_dummy_log(fmt::format("{\"type\":\"practice_sound_scope_ended\",\"boundary\":%u,\"pending\":%u}\n",
			index, practice.sounds.size()));
		practice.sounds.clear();
	}
	// Drain only at the independently guarded owner boundary. Do not consume a waiting sound, retry an
	// executed call, or release pause before the cursor/confirm/cancel requests preceding Resume have run.
	for (u32 count = 0; count < 4 && !practice.sounds.empty() && sound_owner.pause_acknowledged &&
						pbd::practice::native::boundary_ready(ppu);
		++count)
	{
		guest_called = true;
		const auto command = practice.sounds.front();
		practice.sounds.pop_front();
		const auto heard = pbd::practice::native::execute(ppu, command, sound_owner, practice.native.load);
		practice_dummy_log(fmt::format("{\"type\":\"practice_native_call\",\"boundary\":%u,\"operation\":0,\"value\":%u,\"entry\":%u,\"accepted\":%s,\"preserved\":%s,\"readback\":%s,\"pending_sounds\":%u}\n",
			index, command.value, heard.entry, json_bool(heard.accepted), json_bool(heard.preserved),
			json_bool(heard.readback), practice.sounds.size()));
	}
	if (!practice.native.request || !practice.sounds.empty() || !sound_owner.pause_acknowledged ||
		!pbd::practice::native::boundary_ready(ppu))
		return std::nullopt;
	// Consume once before entering guest code; a failed native call is reported and never automatically retried.
	const auto command = *practice.native.request;
	practice.native.request.reset();
	guest_called = true;
	const auto* memory = practice_memory;
	const bool silent = command.kind == pbd::practice::native::operation::option_restore && memory && memory->restore_queued;
	const auto owner = pbd::practice::native::inspect(sound_owner.owned);
	const auto result = pbd::practice::native::execute(ppu, command, owner, practice.native.load);
	practice_dummy_log(fmt::format("{\"type\":\"practice_native_call\",\"boundary\":%u,\"operation\":%u,\"entry\":%u,\"accepted\":%s,\"preserved\":%s,\"readback\":%s,\"silent\":%s}\n",
		index, static_cast<u32>(command.kind), result.entry, json_bool(result.accepted), json_bool(result.preserved),
		json_bool(result.readback), json_bool(silent)));
	return native_outcome(command, result, silent);
}

// What an executed native call leaves behind: its toast and confirm sound (none for a silent restore), the screen a selection
// or the Command List opens, or the end of the run after a partial stage load.
std::optional<replay_control_result> pbd::session_runtime::practice_control_steps::native_outcome(const pbd::practice::native::request& command,
	const pbd::practice::native::result& result, bool silent)
{
	if (!result.accepted)
	{
		if (!silent)
		{
			practice.show_notice("The game didn't accept that\tRestart Practice to try again", std::chrono::seconds(4));
		}
		if (result.load_started)
		{
			log_error("Practice stage load stopped after a partial resource request.");
			close_panel();
			Emu.CallFromMainThread([]()
				{
					Emu.Kill(true, false);
				});
			return replay_control_result::stopped;
		}
	}
	else if (command.kind == pbd::practice::native::operation::command_list ||
			 command.kind == pbd::practice::native::operation::character_select ||
			 command.kind == pbd::practice::native::operation::stage_load)
	{
		close_panel();
		practice.native.screen = command.kind == pbd::practice::native::operation::command_list ? 1 :
		                         command.kind == pbd::practice::native::operation::stage_load   ? 3 :
		                                                                                          2;
		pbd::practice::paint::claim_paint(false, static_cast<u64>(Emu.GetEmulationIdentifier()));
	}
	else if (!silent && (command.kind == pbd::practice::native::operation::option_commit ||
							command.kind == pbd::practice::native::operation::option_restore))
	{
		practice.sounds.push_back(pbd::practice::native::request{pbd::practice::native::operation::sound,
			pbd::practice::native::option::action, static_cast<u32>(pbd::practice::native::sound::confirm), command.generation});
		if (command.kind == pbd::practice::native::operation::option_restore)
		{
			practice.show_notice("Defaults restored", std::chrono::seconds(3));
		}
	}
	return std::nullopt;
}

void pbd::session_runtime::practice_control_steps::queue_native(pbd::practice::native::operation kind, u32 value,
	pbd::practice::native::option choice)
{
	const pbd::practice::native::request command{kind, choice, value,
		static_cast<u64>(Emu.GetEmulationIdentifier()), index};
	if (kind == pbd::practice::native::operation::sound)
	{
		// Rapid input remains audible when an asynchronous PPU flag postpones guest entry. Each edge
		// keeps its own sound request; the bounded queue belongs to this paused Practice scope only.
		if (practice.sounds.size() >= 128)
		{
			practice_dummy_log(fmt::format("{\"type\":\"practice_sound_overflow\",\"boundary\":%u}\n", index));
			return;
		}
		practice.sounds.push_back(command);
		practice_dummy_log(fmt::format("{\"type\":\"practice_sound_queued\",\"boundary\":%u,\"sound\":%u,\"pending\":%u}\n",
			index, value, practice.sounds.size()));
	}
	else
		practice.native.request = command;
}

void pbd::session_runtime::practice_control_steps::queue_sound(pbd::practice::native::sound value)
{
	queue_native(pbd::practice::native::operation::sound, static_cast<u32>(value));
}

u32 pbd::session_runtime::practice_control_steps::pointer_context()
{
	// Each open dropdown or question is its own pointer scope, so a click queued before it opened cannot act on it.
	if (practice.dummy.state == dummy_state::confirm)
		return 48u;
	if (practice.menu.confirm != pbd::practice::confirm_kind::none)
		return 256u + practice.menu.page;
	// The move list, open over the menu, is one more.
	if (practice.menu.move_list.open)
		return 320u;
	if (const auto* memory = practice_memory; memory && memory->set_editor)
		return 384u + memory->set_editor->group;
	return practice.menu.page + (practice.menu.dropdown_open ? (practice.menu.dropdown_sub ? 192u : 128u) : 0u);
}

void pbd::session_runtime::practice_control_steps::remember_position()
{
	const bool native_call_ready = pbd::practice::native::boundary_ready(ppu);
	const auto token = pbd::game_lifecycle::capture_placement(ppu, lifecycle_scope());
	if (token)
	{
		practice.restart.placement = token;
		practice.restart.position = pbd::game_lifecycle::placement::remembered;
		if (practice.rewind && playback.replay.takeover_fast)
		{
			practice.restart.request_moment(token->lifetime);
			request_takeover_capture(index);
		}
	}
	const char* load_buttons = pbd::practice::controls::l3_loads(practice.button_map) ? "{l3}" : "{select}+{r3}";
	practice.show_notice(token ? fmt::format("Position remembered\t%s restarts here", load_buttons) : "Couldn't remember this position",
		std::chrono::seconds(3));
	practice_dummy_log(fmt::format("{\"type\":\"practice_placement_capture\",\"boundary\":%u,\"saved\":%s,\"native_call_ready\":%s,\"stage\":%u,\"stage_generation\":%u,\"pair_generation\":%u,\"positions\":[[%u,%u,%u,%u,%u],[%u,%u,%u,%u,%u]]}\n",
		index, json_bool(token.has_value()), json_bool(native_call_ready), token ? token->lifetime.stage : umax,
		token ? token->lifetime.stage_generation : 0, token ? token->lifetime.pair_generation : 0,
		token ? static_cast<u32>(token->positions[0].x) : 0, token ? static_cast<u32>(token->positions[0].y) : 0,
		token ? static_cast<u32>(token->positions[0].z) : 0, token ? static_cast<u16>(token->positions[0].facing) : 0,
		token ? token->positions[0].yaw_bits : 0, token ? static_cast<u32>(token->positions[1].x) : 0,
		token ? static_cast<u32>(token->positions[1].y) : 0, token ? static_cast<u32>(token->positions[1].z) : 0,
		token ? static_cast<u16>(token->positions[1].facing) : 0, token ? token->positions[1].yaw_bits : 0));
	practice.dummy.ignore_until_release = true;
}

bool pbd::session_runtime::practice_control_steps::refresh_remembered_moment()
{
	const bool current = practice.restart.refresh_moment(engine.session.in_match, [this]
		{
			return lifecycle_scope();
		},
		[this]
		{
			playback.takeover.keyframe = {};
			playback.takeover.capture_pending = false;
			engine.history.practice_anchor = {};
		});
	return current && playback.takeover.keyframe.valid;
}

void pbd::session_runtime::practice_control_steps::queue_reset(pbd::game_lifecycle::placement target,
	pbd::game_lifecycle::placement_variant variant)
{
	if (!pbd::game_lifecycle::requested() || !practice_can_change_situation())
		return;
	if (target == pbd::game_lifecycle::placement::remembered && refresh_remembered_moment())
	{
		restored = restore_takeover("practice_restart", 3, index);
		if (restored)
		{
			practice_restart_after_restore(index);
			practice.restore_moment_display();
			pbd::practice::native::frame_restore(playback.takeover.keyframe.frame_state);
			practice.restart.reset_request.reset();
			practice.pause.requested = false;
			practice.pause.resume_watch.clear();
			// A moment saved from the pause menu resumes through the game's ordinary START path.
			practice.pause.resume_native = read_practice_pause().paused;
			close_panel();
		}
		else
		{
			practice.show_notice("Couldn't return to this moment\tRemember it again with {r3}", std::chrono::seconds(3));
			practice.dummy.ignore_until_release = true;
		}
		return;
	}
	if (!pbd::game_lifecycle::placement_available(target, lifecycle_scope(), practice.restart.placement))
	{
		practice.show_notice(target == pbd::game_lifecycle::placement::remembered ? "Remember a position first" :
																					"This Restart Position isn't available here",
			std::chrono::seconds(3));
		practice.dummy.ignore_until_release = true;
		return;
	}
	pbd::game_lifecycle::practice_reset command;
	command.request_id = ++practice.restart.reset_serial;
	command.lifetime = lifecycle_scope();
	command.target = target;
	command.remembered = practice.restart.placement;
	command.variant = variant;
	if (target == pbd::game_lifecycle::placement::random)
		command.random_seed = host_random_word();
	// A request still pending is replaced whole, with a fresh retry allowance; its resume is already under way.
	const bool replacing = practice.restart.reset_request.has_value();
	if (replacing)
		practice_dummy_log(fmt::format("{\"type\":\"practice_reset_replaced\",\"request_id\":%u,\"replaced\":%u,\"boundary\":%u,\"target\":%u}\n",
			command.request_id, practice.restart.reset_request->request_id, index, static_cast<u32>(target)));
	practice.restart.reset_request = command;
	// Past restart_retry_frames (ten seconds of frames), so a restart pressed during a throw or a knockdown is never
	// cut off by the clock before the frame bound.
	practice.restart.reset_deadline = session_clock::now() + std::chrono::seconds(12);
	practice.restart.reset_retry_from = umax;
	// The game must acknowledge the ordinary resume before entering the full reset. Both input ports stay claimed meanwhile.
	if (!replacing)
		resume_native();
	practice.dummy.mask_ui = true;
}

// SELECT with Cross, R3 or a direction. Restart owns the chord's buttons until they are released.
void pbd::session_runtime::practice_control_steps::restart_chord(u16 chord)
{
	practice.restart.modifier_held = true;
	practice.chord_select_held = true;
	using pbd::game_lifecycle::placement;
	const auto variant = practice.restart.variant;
	if (chord & 0x0400)
		queue_reset(placement::remembered, variant);
	else if (chord & 0x0040)
		queue_reset(placement::centre, variant);
	else if (chord & 0x8000)
		queue_reset(placement::left_wall, variant);
	else if (chord & 0x2000)
		queue_reset(placement::right_wall, variant);
	else if (chord & 0x4000)
		queue_reset(placement::foreground_wall, variant);
	else if (chord & 0x1000)
		queue_reset(placement::background_wall, variant);
	playback.takeover.ignore_pad_until_release = true;
}

void pbd::session_runtime::practice_control_steps::open_panel()
{
	practice.menu.open = true;
	practice.menu.page = category::practice_settings;
	practice.menu.row = 0;
	practice.menu.rail_focus = true;
	practice.menu.dropdown_open = false;
	practice.menu.move_list = {};
	practice.menu.confirm = pbd::practice::confirm_kind::none;
	// Leaving the ready-to-record state returns to the Defense row of the slot that chose Record,
	// with the list focused.
	if (pbd::practice::defense_row(practice.training_mode, practice.menu.return_slot))
	{
		practice.menu.page = category::practice_settings;
		practice.menu.row = practice.menu.return_slot;
		practice.menu.rail_focus = false;
	}
	practice.menu.return_slot = umax;
	if (practice.menu.on_settings)
	{
		practice.menu.page = category::settings;
		practice.menu.row = 0;
		practice.menu.rail_focus = true;
	}
	practice.menu.by_escape = practice.menu.on_settings;
	practice.menu.on_settings = false;
	++practice.menu.generation;
	practice.dummy.ignore_until_release = practice.dummy.pad != 0;
	practice.dummy.mask_ui = true;
	practice.pause.requested = false;
	// The menu now owns the game's pause: a resume not sent yet, or one the game never took, must not close it from under the menu.
	practice.pause.resume_native = false;
	practice.pause.resume_injected = false;
	practice.pause.resume_watch.clear();
	practice_dummy_log(fmt::format("{\"type\":\"practice_menu_open\",\"boundary\":%u,\"page\":%u,\"pause\":%u,\"flag\":%u,\"ran\":%s,\"counter\":%u,\"native_owner\":true}\n",
		index, practice.menu.page, practice.native.paused ? 1u : 0u, practice.native.flag ? 1u : 0u,
		json_bool(practice.native.ran), practice.boundary_counter));
}

// Rows in the category in view. Move List, Character Selection, Settings and Exit hold one action row each.
u32 pbd::session_runtime::practice_control_steps::practice_row_count()
{
	switch (practice.menu.page)
	{
	case category::practice_settings: return pbd::practice::practice_row_count(practice.training_mode);
	case category::restart_settings: return pbd::practice::restart_rows::count;
	case category::display_settings: return pbd::practice::display_rows::count;
	case category::stage_selection: return pbd::practice::stage::row_count;
	default: return 1;
	}
}

// Up/Down in the list.
u32 pbd::session_runtime::practice_control_steps::practice_row_step(bool down)
{
	return pbd::practice::wrap_step(practice.menu.row, practice_row_count(), down);
}

// The Defense row (a dummy_rows value) at a row of the category in view, if it is one.
std::optional<u32> pbd::session_runtime::practice_control_steps::practice_defense_row(u32 row)
{
	if (practice.menu.page != category::practice_settings)
		return std::nullopt;
	return pbd::practice::defense_row(practice.training_mode, row);
}

// The action slot at the focused row, if the focused row is one of Defense's eight slots.
std::optional<u32> pbd::session_runtime::practice_control_steps::practice_focused_slot()
{
	const auto defense = practice_defense_row(practice.menu.row);
	if (!defense || *defense >= pbd::practice::dummy_rows::slot_count)
		return std::nullopt;
	return defense;
}

// True when L1/R1 set the focused row's frequency: a filled dummy slot in Defense with the list focused.
// L1/R1 do nothing anywhere else.
bool pbd::session_runtime::practice_control_steps::practice_frequency_row()
{
	const auto slot = practice_focused_slot();
	return !practice.menu.rail_focus && slot &&
	       practice.menu.confirm == pbd::practice::confirm_kind::none &&
	       practice.dummy.state != dummy_state::recording &&
	       (!practice.dummy.slots[*slot].frames.empty() || !practice.dummy.slots[*slot].moves.empty());
}

// The current game option values, or nothing while unreadable; routed Dummy Action reads as the player's own, Random
// Counter Hit as Off.
std::optional<std::array<u32, pbd::practice::game_option_count>> pbd::session_runtime::practice_control_steps::practice_game_values()
{
	const auto native = pbd::practice::native::inspect(true);
	if (!native.practice)
		return std::nullopt;
	std::array<u32, pbd::practice::game_option_count> values{};
	for (u32 i = 0; i < values.size(); ++i)
		if (!read_word(native.practice + practice_option_offsets[i], values[i]) || values[i] > practice_option_maximum[i])
			return std::nullopt;
	if (practice.native.route.controlled && values[0] == practice.native.route.written[0])
		values[0] = practice.native.route.action[0];
	if (practice.reactions.counter_hit.random)
		values[1] = 0;
	return values;
}
