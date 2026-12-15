#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/practice/pbd_practice_frames.h"
#include "pbd_practice_start.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace start = pbd::practice::start;

void pbd::session_runtime::practice_control_steps::observe_frame()
{
	const auto pause = read_practice_pause();
	practice.native.ran = pbd::practice::controls::frame_ran(practice.boundary_counter_valid, practice.boundary_counter,
		pause.valid, pause.counter);
	practice.native.pause_valid = pause.valid;
	practice.native.flag = pause.paused;
	practice.native.menu_word = pause.valid && pause.menu != 0;
	practice.native.paused = pbd::practice::controls::native_paused(pause.paused, practice.native.ran);
	log_practice_select(index);
	// Gameplay runs after input conversion. The Practice frame counter advances exactly once between entrances only for an
	// unpaused Practice frame.
	const bool advancing = practice.history_pending && practice.boundary_counter_valid && pause.valid &&
	                       pause.counter == practice.boundary_counter + 1;
	const bool counter_jump = practice.history_pending && practice.boundary_counter_valid && pause.valid &&
	                          pause.counter != practice.boundary_counter && pause.counter != practice.boundary_counter + 1;
	practice.frame_advanced = advancing;
	if (counter_jump)
	{
		practice.precision.reset();
		practice.lessons.invalidate_capture();
	}
	update_input_history(advancing);
	discard_unplayed_input(pause, advancing);
	practice.history_pending = false;
	practice.record_word_valid = false;
	practice.play_before.valid = false;
	practice.boundary_counter_valid = pause.valid;
	practice.boundary_counter = pause.counter;
	practice.view.inputs = practice.history.inputs();
	update_damage(pause, advancing, counter_jump);
	// The panels follow the Practice fight dispatcher, hiding at K.O. and selection. This path runs only on fresh
	// boundaries, so the panels describe presented frames rather than correction re-execution.
	{
		u32 phase_mode = 0, phase_scene = 0, phase_pending = 0;
		practice.view.fight_live = read_word(pbd::supported_game::game_mode_address, phase_mode) &&
		                           read_word(pbd::supported_game::scene_address, phase_scene) &&
		                           read_word(game_address::pending_phase, phase_pending) && pbd::practice::practice_fight(phase_mode, phase_scene, phase_pending);
	}
	memory_boundary();
	pbd::practice::native::frame_boundary(pause.counter, pause.valid && practice.view.fight_live);
	for (const auto& event : pbd::practice::native::frame_events())
		practice_dummy_log(fmt::format("{\"type\":\"practice_frame_event\",\"boundary\":%u,\"counter\":%u,\"pc\":%u,\"side\":%u,\"move\":%u,\"cursor\":%u,\"queued\":%u,\"state\":%u,\"flags\":%u,\"window_start\":%u,\"window_end\":%u,\"target\":%u}\n",
			index, event.counter, event.pc, event.side, event.move, event.cursor, event.queued, event.state, event.flags,
			event.window_start, event.window_end, event.target));
	pbd::practice::native::frame_events_clear();
	publish_frame_data(pause);
	if (!practice.rewind_quiet)
		practice_dummy_log(fmt::format("{\"type\":\"practice_boundary\",\"index\":%u,\"boundary\":%u,\"counter\":%u,\"pause_read\":%s,\"paused\":%s,\"native_pause_state\":%u,\"native_pause_request\":%u,\"native_menu_state\":%u,\"session_mode\":%u,\"advancing\":%s}\n",
			index, index, pause.counter, json_bool(pause.valid), json_bool(pause.paused), pause.blocked, pause.request, pause.menu, pause.mode, json_bool(advancing)));
}

void pbd::session_runtime::practice_control_steps::update_movement_streak()
{
	{
		const u16 word = practice.history_words[0];
		const auto& side = practice.history_sides[0];
		if (const auto ended = practice.streak.frame(side ? pbd::practice::movement::oriented(word, *side) : word))
		{
			u32 p1_row = umax;
			const bool has_move = ended->what != pbd::practice::streak::kind::wavedash || !read_word(game_address::selected_rows[0], p1_row) || p1_row > 0xff ||
			                      pbd::practice::movement::wavedash_character(p1_row);
			const bool shown = pbd::practice::shown_displays(practice.view).movement_streaks && has_move;
			const char* kind = ended->what == pbd::practice::streak::kind::wavedash      ? "wavedash" :
			                   ended->what == pbd::practice::streak::kind::single_cancel ? "single_cancel" :
			                                                                               "backdash_cancel";
			practice_dummy_log(fmt::format("{\"type\":\"practice_streak\",\"boundary\":%u,\"kind\":\"%s\",\"count\":%u,\"per_second\":%.3f,\"cancel_frames\":%.1f,\"shown\":%s}\n",
				index, kind, ended->count, ended->per_second, ended->cancel_frames, json_bool(shown)));
			if (shown)
			{
				practice.show_notice(pbd::practice::streak::text(*ended), std::chrono::milliseconds(pbd::practice::streak::shown_frames * 1000 / 60));
			}
		}
	}
}

void pbd::session_runtime::practice_control_steps::update_input_precision()
{
	namespace precision = pbd::practice::precision;
	namespace moves = pbd::practice::dummy_move;
	const auto& side = practice.history_sides[0];
	if (!side || practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::ready ||
		!pbd::practice::native::boundary_readable(ppu))
	{
		practice.precision.reset();
		return;
	}
	constexpr u32 actor = game_address::actor(0);
	const u32 bank = moves::native_word(actor + 0x50), allocation = moves::native_word(actor + 0xc4);
	precision::performed performed;
	if (bank >= pbd::supported_game::data_block.begin && bank <= 0x7ffffd00 &&
		pbd::move_list::table_member(bank, 0x1e0, 0x4c, allocation, 8192, moves::native_word) &&
		pbd::practice::frames::attack_window(moves::native_half(allocation + 0x44), moves::native_half(allocation + 0x46), moves::native_half(allocation + 0x24)))
	{
		performed = {allocation, moves::native_half(actor + 0x96), moves::native_half(allocation + 0x44),
			precision::move_name(moves::native_word(allocation), [](u32 address) -> u32
				{
					u8 value = 0;
					return vm::try_access(address, &value, sizeof(value), false) ? value : umax;
				})};
	}
	practice.precision.frame(pbd::practice::movement::oriented(practice.history_words[0], *side),
		moves::native_half(actor + 0x42), performed);
}

void pbd::session_runtime::practice_control_steps::discard_unplayed_input(const practice_pause_observation& pause, bool advancing)
{
	if (practice.play_before.valid && !advancing && practice.dummy.state == dummy_state::playing &&
		practice.dummy.preview == practice.play_before.preview)
	{
		const auto& before = practice.play_before;
		practice.dummy.have_play_slot = before.have_slot;
		practice.dummy.play_slot = before.slot;
		practice.dummy.play_pos = before.position;
		practice.dummy.wait = before.wait;
		practice.dummy.rng = before.rng;
		practice.dummy.cycles = before.cycles;
		practice.movement.pos = before.movement;
		practice.dummy.phase = before.phase;
		practice.dummy.gate = before.gate;
		practice.dummy.gap_over = before.gap_over;
		practice.dummy.neutral_run = before.neutral_run;
		practice.dummy.caps = before.caps;
		practice.dummy.moved = before.moved;
		practice.dummy.facing.caps = before.facing_caps;
		practice.dummy.move_gate = before.move_gate;
		practice.movement.started = before.movement_started;
		practice.dummy.facing.proven = before.facing_proven;
		practice.dummy.turn.frames = before.turn;
		practice.dummy.flow_given = before.flow_given;
		practice.dummy.play_first = before.play_first;
		practice.dummy.flow = before.flow;
		practice_dummy_log(fmt::format("{\"type\":\"dummy_preparation_discard\",\"boundary\":%u,\"source_boundary\":%u,\"position\":%u,\"pause_read\":%s,\"paused\":%s}\n",
			index, practice.history_index, before.position, json_bool(pause.valid), json_bool(pause.paused)));
	}
}

void pbd::session_runtime::practice_control_steps::update_input_history(bool advancing)
{
	if (advancing)
	{
		practice.history.sample(practice.history_index, practice.history_words);
		++practice.input_frame;
		// P1's own movement streaks, read toward and away from the opponent on the side P1 was read on. A wavedash
		// streak shows only for a fighter with a crouch dash (P1's character-table row); an unreadable row holds none back.
		update_movement_streak();
		update_input_precision();
		practice_capture_inputs();
		// The take keeps each word relative to the side the game read it with (practice_dummy_slot).
		if (practice.record_word_valid && practice.dummy.state == dummy_state::recording &&
			practice.dummy.pending.words.size() < 1800)
		{
			if (practice.dummy.pending.words.empty())
				practice.dummy.pending.side = practice.record_side;
			practice.dummy.pending.words.push_back(pbd::practice::movement::record_word(practice.record_word, practice.record_side));
		}
	}
}

void pbd::session_runtime::practice_control_steps::update_damage(const practice_pause_observation& pause, bool advancing, bool counter_jump)
{
	std::array<u32, 2> health{};
	const bool health_ok = advancing && read_word(game_address::actor(0) + game_address::actor_health, health[0]) && read_word(game_address::actor(1) + game_address::actor_health, health[1]) &&
	                       health[0] <= (1000u << 16) && health[1] <= (1000u << 16);
	// Once the health reader passes, the totals are readings (0 until the first hit) rather than "---".
	if (health_ok)
		for (auto& fighter : practice.view.fighters)
		{
			if (!fighter.total_damage)
				fighter.total_damage = 0u;
			if (!fighter.hits)
				fighter.hits = 0u;
			if (!fighter.combo_damage)
				fighter.combo_damage = 0u;
		}
	if (health_ok && practice.health_valid)
	{
		std::array<u32, 2> dealt{};
		for (u32 side = 0; side < 2; ++side)
			if (health[side] < practice.health_previous[side])
			{
				// A drop in one fighter's health is the other fighter's damaging hit.
				auto& attacker = practice.view.fighters[1 - side];
				const u32 damage = (practice.health_previous[side] - health[side] + 0xffff) >> 16;
				dealt[1 - side] = damage;
				attacker.damage = damage;
				attacker.total_damage = attacker.total_damage.value_or(0u) + damage;
				// Fighter 1 is the dummy: a hit for Offense's Action After a Hit or Block.
				if (side == 1)
					practice.dummy.hit = true;
			}
		// Hits and Combo Damage follow each attacker's latest combo. Only the dummy has a rest reading to end P1's.
		for (u32 attacker = 0; attacker < 2; ++attacker)
		{
			auto& combo = practice.combos[attacker];
			combo.frame(dealt[attacker], attacker == 0 ? practice.dummy.rest : std::nullopt);
			practice.view.fighters[attacker].hits = combo.hits;
			practice.view.fighters[attacker].combo_damage = combo.damage;
		}
	}
	if (health_ok)
	{
		practice.health_previous = health;
		practice.health_valid = true;
	}
	else if (advancing || !pause.valid || counter_jump)
		practice.health_valid = false;
}

void pbd::session_runtime::practice_control_steps::publish_frame_data(const practice_pause_observation& pause)
{
	{
		const auto number = [](const auto& value)
		{
			return value ? std::to_string(*value) : std::string("null");
		};
		pbd::practice::native::frame_feedback(practice.view.fighters);
		const auto& frames = pbd::practice::native::frame_results();
		const auto& calculated = pbd::practice::native::frame_calculated();
		const auto& references = pbd::practice::native::frame_references();
		for (u32 side = 0; side < 2; ++side)
		{
			const auto& reading = frames[side];
			const auto& reached = calculated[side];
			auto& shown = practice.view.fighters[side];
			const bool current = reached.move != 0 && reached.move == reading.move;
			// Hit Properties belongs to the same contact as Hit / Block, so it shows and clears with it.
			shown.hit_level = current && reached.contacted ? pbd::practice::frames::hit_level_text(reached.level) : std::string_view{};
			shown.calculated = reading.move == references[side].allocation ? references[side] : pbd::practice::reference::result{};
			if (!practice.changed_frame_data(side, reading.revision, reached.revision))
				continue;
			practice_dummy_log(fmt::format("{\"type\":\"practice_frame_data\",\"boundary\":%u,\"counter\":%u,\"side\":%u,\"startup_qualified\":true,\"advantage_qualified\":true,\"move\":%u,\"startup\":%s,\"on_block\":%s,\"on_hit\":%s,\"on_whiff\":%s,\"whiff_last_active\":%s,\"whiff_ready\":%s,\"contact\":%u,\"impact\":%s,\"attacker_ready\":%s,\"defender_ready\":%s,\"contact_flags\":%u,\"pending_reaction\":%u,\"defender_state\":%u,"
										   "\"calculated_move\":%u,\"calculated_contacted\":%s,\"calculated_contact\":%u,\"calculated_reaction\":%u,\"calculated_advantage\":%s,\"calculated_attacker_ready\":%s,\"calculated_defender_ready\":%s,\"calculated_label\":%u,\"calculated_level\":%u}\n",
				index, pause.counter, side, reading.move, number(reading.startup), number(reading.on_block),
				number(reading.on_hit), number(reading.on_whiff), number(reading.whiff_last_active), number(reading.whiff_ready), static_cast<u32>(reading.outcome), number(reading.impact), number(reading.attacker_ready), number(reading.defender_ready),
				reading.contact_flags, reading.pending_reaction, reading.defender_state,
				reached.move, json_bool(reached.contacted), static_cast<u32>(reached.outcome), reached.reaction, number(reached.advantage), number(reached.attacker_ready), number(reached.defender_ready),
				static_cast<u32>(reached.label), reached.level));
			const auto& reference = shown.calculated;
			practice_dummy_log(fmt::format("{\"type\":\"practice_reference_data\",\"boundary\":%u,\"side\":%u,\"move\":%u,\"startup\":%s,\"active\":%s,\"recovery\":%s,\"block_stun\":%s,\"hit_stun\":%s,\"on_block\":%s,\"on_hit\":%s}\n",
				index, side, reference.allocation, number(reference.startup), number(reference.active), number(reference.recovery),
				number(reference.block_stun), number(reference.hit_stun), number(reference.on_block), number(reference.on_hit)));
			// The readiness behind the text; "*" follows the number of the branch that was taken.
			std::string logged = shown.advantage_text;
			if (shown.advantage_marked_size)
				logged.insert(shown.advantage_marked_at + shown.advantage_marked_size, "*");
			practice_dummy_log(fmt::format("{\"type\":\"practice_frame_readiness\",\"boundary\":%u,\"side\":%u,\"move\":%u,\"text\":\"%s\",\"attacker_state\":%u,\"defender_state\":%u,"
										   "\"attacker_alt\":%s,\"defender_alt\":%s,\"alternative\":%s,\"whiff_alternative\":%s,\"defender_chooses\":%s,\"taken\":%u}\n",
				index, side, reached.move, logged, static_cast<u32>(reached.attacker_state), static_cast<u32>(reached.defender_state),
				number(reached.attacker_alt), number(reached.defender_alt), number(reached.alternative), number(reached.whiff_alternative),
				json_bool(reached.defender_chooses), static_cast<u32>(reached.taken)));
		}
		judge_punishment(pause);
	}
}

void pbd::session_runtime::practice_control_steps::judge_punishment(const practice_pause_observation& pause)
{
	const auto& calculated = pbd::practice::native::frame_calculated();
	const auto number = [](const auto& value)
	{
		return value ? std::to_string(*value) : std::string("null");
	};
	// Punishment practice; nothing is judged while the player drives the dummy.
	const bool player_drives_dummy = practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::ready;
	const auto judged = practice.view.fight_live && pause.valid && !player_drives_dummy ?
	                        practice.punish.boundary(calculated[0], calculated[1], pause.counter) :
	                        std::nullopt;
	if (judged)
	{
		const bool shown = pbd::practice::shown_displays(practice.view).frame_data;
		practice_dummy_log(fmt::format("{\"type\":\"practice_punish\",\"boundary\":%u,\"counter\":%u,\"punished\":%s,\"advantage\":%d,\"crouching\":%s,\"startup\":%s,\"frames\":%u,\"blocked\":%s,\"shown\":%s}\n",
			index, pause.counter, json_bool(judged->outcome == pbd::practice::punish::verdict::punished), judged->advantage, json_bool(judged->crouching),
			number(judged->startup), judged->frames, json_bool(judged->blocked), json_bool(shown)));
		if (shown)
		{
			practice.show_notice(pbd::practice::punish::text(*judged), std::chrono::milliseconds(pbd::practice::punish::shown_frames * 1000 / 60));
		}
	}
}
