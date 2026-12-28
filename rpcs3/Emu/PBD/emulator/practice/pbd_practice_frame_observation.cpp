#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/practice/pbd_move_data.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "Emu/PBD/core/practice/pbd_practice_whiff.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"

void pbd::session_runtime::practice_control_steps::observe_frame()
{
	const auto pause = read_practice_pause();
	practice.native.ran = pbd::practice::controls::frame_ran(practice.boundary_counter_valid, practice.boundary_counter,
		pause.valid, pause.counter);
	practice.native.pause_valid = pause.valid;
	practice.native.flag = pause.paused;
	practice.native.menu_word = pause.valid && pause.menu != 0;
	practice.native.paused = pbd::practice::controls::native_paused(pause.paused, practice.native.ran);
	log_select(index);
	// Gameplay runs after input conversion. The Practice frame counter advances exactly once between entrances only for an
	// unpaused Practice frame.
	const bool advancing = practice.completed.pending && practice.boundary_counter_valid && pause.valid &&
	                       pause.counter == practice.boundary_counter + 1;
	const bool counter_jump = practice.completed.pending && practice.boundary_counter_valid && pause.valid &&
	                          pause.counter != practice.boundary_counter && pause.counter != practice.boundary_counter + 1;
	practice.frame_advanced = advancing;
	if (counter_jump)
	{
		practice.found.precision.reset();
		practice.lessons.invalidate_capture();
	}
	frame_watch watch{practice.found, practice.completed, practice.chosen, practice.dummy, practice.view, ppu, index};
	if (advancing)
	{
		++practice.input_frame;
		watch.input_history();
		capture().capture_inputs();
	}
	watch.discard_unplayed(pause, advancing);
	practice.completed.pending = false;
	practice.chosen.clear();
	practice.left_boundary(pause);
	practice.view.inputs = practice.found.history.inputs();
	watch.damage(pause, advancing, counter_jump);
	// The panels hide at K.O. and selection. This path runs only on fresh boundaries, so the panels describe presented
	// frames rather than correction re-execution.
	u32 mode = 0, scene = 0, phase = 0;
	practice.view.fight_live = read_word(pbd::supported_game::game_mode_address, mode) && read_word(pbd::supported_game::scene_address, scene) &&
	                           read_word(game_address::pending_phase, phase) && pbd::practice::practice_fight(mode, scene, phase);
	store().at_boundary();
	pbd::practice::native::frame_boundary(pause.counter, pause.valid && practice.view.fight_live);
	watch.log_events();
	watch.frame_data(pause);
	watch.punishment(pause);
	if (!practice.quiet)
		practice.dummy.log(pbd::json::object_writer{}
				.string("type", "practice_boundary")
				.integer("index", index)
				.integer("boundary", index)
				.integer("counter", pause.counter)
				.boolean("pause_read", pause.valid)
				.boolean("paused", pause.paused)
				.integer("native_pause_state", pause.blocked)
				.integer("native_pause_request", pause.request)
				.integer("native_menu_state", pause.menu)
				.integer("session_mode", pause.mode)
				.boolean("advancing", advancing)
				.line());
}

// Player 1's movement streaks, read toward and away from the opponent on the side P1 was read on.
void pbd::session_runtime::frame_watch::movement_streak()
{
	namespace streak = pbd::practice::streak;
	const u16 word = completed.words[0];
	const auto& side = completed.sides[0];
	const auto ended = found.streak.frame(side ? pbd::practice::movement::oriented(word, *side) : word);
	if (!ended)
		return;
	// A wavedash streak shows only for a fighter with a crouch dash; an unreadable row holds none back.
	u32 p1_row = umax;
	const bool has_move = ended->what != streak::kind::wavedash || !read_word(game_address::selected_rows[0], p1_row) || p1_row > 0xff ||
	                      pbd::practice::movement::wavedash_character(p1_row);
	const bool shown = pbd::practice::shown_displays(view).movement_streaks && has_move;
	const char* kind = ended->what == streak::kind::wavedash      ? "wavedash" :
	                   ended->what == streak::kind::single_cancel ? "single_cancel" :
	                                                                "backdash_cancel";
	dummy.log(practice_row("practice_streak", index)
			.string("kind", kind)
			.integer("count", ended->count)
			.fixed("per_second", ended->per_second, 3)
			.fixed("cancel_frames", ended->cancel_frames, 1)
			.boolean("shown", shown)
			.line());
	if (shown)
		view.show_notice(streak::text(*ended), std::chrono::milliseconds(streak::shown_frames * 1000 / 60));
}

// What the game's own code reported about both fighters' moves since the last boundary.
void pbd::session_runtime::frame_watch::log_events()
{
	for (const auto& event : pbd::practice::native::frame_events())
		dummy.log(practice_row("practice_frame_event", index)
				.integer("counter", event.counter)
				.integer("pc", event.pc)
				.integer("side", event.side)
				.integer("move", event.move)
				.integer("cursor", event.cursor)
				.integer("queued", event.queued)
				.integer("state", event.state)
				.integer("flags", event.flags)
				.integer("window_start", event.window_start)
				.integer("window_end", event.window_end)
				.integer("target", event.target)
				.line());
	pbd::practice::native::frame_events_clear();
}

// How exactly Player 1 presses: the inputs of the frame that just ran beside the attack it performs, if any.
void pbd::session_runtime::frame_watch::input_precision()
{
	namespace precision = pbd::practice::precision;
	const auto& side = completed.sides[0];
	if (!side || dummy.state == dummy_state::recording || dummy.state == dummy_state::ready ||
		!pbd::practice::native::boundary_readable(ppu))
	{
		found.precision.reset();
		return;
	}
	using pbd::guest_memory::halfword, pbd::guest_memory::word;
	constexpr u32 actor = game_address::actor(0);
	const u32 moveset = word(actor + actor_field::moveset), move = word(actor + actor_field::move);
	const bool move_known = pbd::move_data::moveset_address(moveset) &&
	                        pbd::move_data::contains(moveset, pbd::move_data::moves, move, word);
	precision::performed performed;
	if (move_known && pbd::practice::frames::attack_window(
						  halfword(move + move_field::attack_first), halfword(move + move_field::attack_last), halfword(move + move_field::length)))
		performed = {move, halfword(actor + actor_field::frame), halfword(move + move_field::attack_first),
			precision::move_name(word(move + move_field::name), pbd::guest_memory::byte)};
	found.precision.frame(pbd::practice::movement::oriented(completed.words[0], *side), halfword(actor + actor_field::row), performed);
}

void pbd::session_runtime::frame_watch::discard_unplayed(const practice_pause_observation& pause, bool advancing)
{
	if (chosen.play_before && !advancing && dummy.state == dummy_state::playing)
	{
		static_cast<dummy_play_position&>(dummy) = *chosen.play_before;
		dummy.log(practice_row("dummy_preparation_discard", index)
				.integer("source_boundary", completed.index)
				.integer("position", dummy.play_pos)
				.boolean("pause_read", pause.valid)
				.boolean("paused", pause.paused)
				.line());
	}
}

// The words of the frame that just ran, for the input display, the streaks and a take in progress. A frame that did not run
// has none.
void pbd::session_runtime::frame_watch::input_history()
{
	found.history.sample(completed.index, completed.words);
	movement_streak();
	input_precision();
	// The take keeps each word relative to the side the game read it with (practice_dummy_slot).
	auto& take = dummy.pending;
	if (chosen.recorded && dummy.state == dummy_state::recording && take.words.size() < pbd::practice::max_take_words)
	{
		if (take.words.empty())
			take.side = chosen.side;
		take.words.push_back(pbd::practice::movement::record_word(chosen.word, chosen.side));
	}
}

// The damage numbers: a drop in one fighter's health on the frame that just ran is the other fighter's damaging hit.
void pbd::session_runtime::frame_watch::damage(const practice_pause_observation& pause, bool advancing, bool counter_jump)
{
	constexpr u32 full_health = 1000u << 16;
	std::array<u32, 2> health{};
	const bool readable = advancing && read_word(game_address::actor(0) + actor_field::life, health[0]) &&
	                      read_word(game_address::actor(1) + actor_field::life, health[1]) && health[0] <= full_health && health[1] <= full_health;
	if (!readable)
	{
		// A frame that did not run leaves the last reading standing.
		if (advancing || !pause.valid || counter_jump)
			found.health_valid = false;
		return;
	}
	// Once the health can be read, the totals are readings (0 until the first hit) rather than "---".
	for (auto& fighter : view.fighters)
	{
		fighter.total_damage = fighter.total_damage.value_or(0u);
		fighter.hits = fighter.hits.value_or(0u);
		fighter.combo_damage = fighter.combo_damage.value_or(0u);
	}
	if (found.health_valid)
	{
		std::array<u32, 2> dealt{};
		for (u32 side = 0; side < 2; ++side)
			if (health[side] < found.health_previous[side])
			{
				auto& attacker = view.fighters[1 - side];
				const u32 amount = (found.health_previous[side] - health[side] + 0xffff) >> 16;
				dealt[1 - side] = amount;
				attacker.damage = amount;
				attacker.total_damage = attacker.total_damage.value_or(0u) + amount;
				// Fighter 1 is the dummy: a hit for Offense's Action After a Hit or Block.
				if (side == 1)
					dummy.hit = true;
			}
		// Hits and Combo Damage follow each attacker's latest combo. Only the dummy has a rest reading to end P1's.
		for (u32 attacker = 0; attacker < 2; ++attacker)
		{
			auto& combo = found.combos[attacker];
			combo.frame(dealt[attacker], attacker == 0 ? dummy.rest : std::nullopt);
			view.fighters[attacker].hits = combo.hits;
			view.fighters[attacker].combo_damage = combo.damage;
		}
	}
	found.health_previous = health;
	found.health_valid = true;
}

// The fighters' panels: startup, advantage and hit level of the move each performs, with a log line when they change.
void pbd::session_runtime::frame_watch::frame_data(const practice_pause_observation& pause)
{
	pbd::practice::native::frame_feedback(view.fighters);
	const auto& references = pbd::practice::native::frame_references();
	for (u32 side = 0; side < 2; ++side)
	{
		const auto& reading = pbd::practice::native::frame_attacks()[side];
		const auto& reached = pbd::practice::native::frame_calculated()[side];
		auto& shown = view.fighters[side];
		const bool current = reached.move != 0 && reached.move == reading.move;
		// Hit Properties belongs to the same contact as Hit / Block, so it shows and clears with it.
		shown.hit_level = current && reached.contacted ? pbd::practice::frames::hit_level_text(reached.level) : std::string_view{};
		shown.calculated = reading.move == references[side].allocation ? references[side] : pbd::practice::reference::result{};
		if (found.changed(side, reading.revision, reached.revision))
			log_frame_data(side, pause.counter);
	}
}

// One fighter's frame data in three records: what was observed beside what was calculated, the move's own table values, and the
// readiness of both fighters behind the shown text.
void pbd::session_runtime::frame_watch::log_frame_data(u32 side, u32 counter)
{
	const auto& reading = pbd::practice::native::frame_attacks()[side];
	const auto& reached = pbd::practice::native::frame_calculated()[side];
	const auto& shown = view.fighters[side];
	dummy.log(practice_row("practice_frame_data", index)
			.integer("counter", counter)
			.integer("side", side)
			.integer("move", reading.move)
			.integer("startup", reading.startup)
			.integer("on_whiff", reading.on_whiff)
			.integer("whiff_last_active", reading.last_active)
			.integer("whiff_ready", reading.ready)
			.integer("calculated_move", reached.move)
			.boolean("calculated_contacted", reached.contacted)
			.integer("calculated_contact", static_cast<u32>(reached.outcome))
			.integer("calculated_reaction", reached.reaction)
			.integer("calculated_advantage", reached.advantage)
			.integer("calculated_attacker_ready", reached.attacker_ready)
			.integer("calculated_defender_ready", reached.defender_ready)
			.integer("calculated_label", static_cast<u32>(reached.label))
			.integer("calculated_level", reached.level)
			.line());
	const auto& reference = shown.calculated;
	dummy.log(practice_row("practice_reference_data", index)
			.integer("side", side)
			.integer("move", reference.allocation)
			.integer("startup", reference.startup)
			.integer("active", reference.active)
			.integer("recovery", reference.recovery)
			.integer("block_stun", reference.block_stun)
			.integer("hit_stun", reference.hit_stun)
			.integer("on_block", reference.on_block)
			.integer("on_hit", reference.on_hit)
			.line());
	// "*" follows the number of the branch that was taken.
	std::string text = shown.advantage_text;
	if (shown.advantage_marked_size)
		text.insert(shown.advantage_marked_at + shown.advantage_marked_size, "*");
	dummy.log(practice_row("practice_frame_readiness", index)
			.integer("side", side)
			.integer("move", reached.move)
			.string("text", text)
			.integer("attacker_state", static_cast<u32>(reached.attacker_state))
			.integer("defender_state", static_cast<u32>(reached.defender_state))
			.integer("attacker_alt", reached.attacker_alt)
			.integer("defender_alt", reached.defender_alt)
			.integer("alternative", reached.alternative)
			.integer("whiff_alternative", reached.whiff_alternative)
			.boolean("defender_chooses", reached.defender_chooses)
			.integer("taken", static_cast<u32>(reached.taken))
			.line());
}

// Punishment practice; nothing is judged while the player drives the dummy.
void pbd::session_runtime::frame_watch::punishment(const practice_pause_observation& pause)
{
	namespace punish = pbd::practice::punish;
	const bool player_drives_dummy = dummy.state == dummy_state::recording || dummy.state == dummy_state::ready;
	if (!view.fight_live || !pause.valid || player_drives_dummy)
		return;
	const auto& calculated = pbd::practice::native::frame_calculated();
	const auto judged = found.punish.boundary(calculated[0], calculated[1], pause.counter);
	if (!judged)
		return;
	const bool shown = pbd::practice::shown_displays(view).frame_data;
	dummy.log(practice_row("practice_punish", index)
			.integer("counter", pause.counter)
			.boolean("punished", judged->outcome == punish::verdict::punished)
			.integer("advantage", judged->advantage)
			.boolean("crouching", judged->crouching)
			.integer("startup", judged->startup)
			.integer("frames", judged->frames)
			.boolean("blocked", judged->blocked)
			.boolean("shown", shown)
			.line());
	if (shown)
		view.show_notice(punish::text(*judged), std::chrono::milliseconds(punish::shown_frames * 1000 / 60));
}
