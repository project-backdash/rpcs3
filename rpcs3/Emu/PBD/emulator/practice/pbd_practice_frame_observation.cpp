#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_practice_frame_observer.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "Emu/PBD/core/practice/pbd_practice_whiff.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/System.h"

#include <utility>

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
	watch.frame_data(pause);
	watch.punishment(pause);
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
	auto& dealt = found.dealt = {};
	const bool readable = advancing && read_word(game_address::actor(0) + actor_field::life, health[0]) &&
	                      read_word(game_address::actor(1) + actor_field::life, health[1]) && health[0] <= full_health && health[1] <= full_health;
	if (!readable)
	{
		// A pause leaves the run intact. Across missing battle frames keep the completed totals,
		// but the next drop in life cannot be assigned to that same run.
		if (advancing || counter_jump)
			for (auto& combo : found.combos)
				combo.active = false;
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
		for (u32 side = 0; side < 2; ++side)
			if (health[side] < found.health_previous[side])
			{
				auto& attacker = view.fighters[1 - side];
				const u32 amount = pbd::practice::damage_dealt(found.health_previous[side], health[side]);
				dealt[1 - side] = amount;
				attacker.damage = amount;
				attacker.total_damage = attacker.total_damage.value_or(0u) + amount;
				// Fighter 1 is the dummy: a hit for Offense's Action After a Hit or Block.
				if (side == 1)
					dummy.hit = true;
			}
		// Only the dummy has a rest reading. A tracked reaction can outlast the fallback timeout on either side.
		const auto& data = pbd::practice::native::frame_contacts();
		for (u32 attacker = 0; attacker < 2; ++attacker)
		{
			auto& combo = found.combos[attacker];
			const auto& reached = data.latest[attacker];
			const bool split = reached.impact != found.combo_impacts[attacker] &&
			                   (reached.starts_combo() || reached.outcome == pbd::practice::frames::contact::block);
			if (dealt[attacker] || split)
				found.combo_impacts[attacker] = reached.impact;
			// A contact clears the wall reaction before its damage is read here.
			if (data.wall_damage(1 - attacker))
				combo.wall(std::exchange(dealt[attacker], 0u));
			auto rest = attacker == 0 ? dummy.rest : std::nullopt;
			if (!rest && data.following_hit(1 - attacker))
				rest = false;
			if (dealt[attacker] && reached.grounded)
				combo.ground();
			else
				combo.frame(dealt[attacker], rest, split);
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
	for (u32 side = 0; side < 2; ++side)
	{
		const auto& reading = pbd::practice::native::frame_attacks()[side];
		const auto& reached = pbd::practice::native::frame_calculated()[side];
		auto& shown = view.fighters[side];
		const bool current = reached.move != 0 && reached.move == reading.move;
		// Hit Properties belongs to the same contact as Hit / Block, so it shows and clears with it.
		shown.hit_level = current && reached.contacted ? pbd::practice::frames::hit_level_text(reached.level) : std::string_view{};
		if (found.changed(side, reading.revision, reached.revision))
			log_frame_data(side, pause.counter);
	}
}

// One fighter's observed and calculated frame data and the readiness of both fighters behind the shown text.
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
			.integer("defender_guard", reached.defender_guard)
			.integer("guard_advantage", reached.guard_advantage)
			.boolean("defender_chooses", reached.defender_chooses)
			.integer("taken", static_cast<u32>(reached.taken))
			.line());
}

namespace
{
	// Running hits, displayed hits, damage and expiry, the damaging COUNTER refresh and both display gates.
	constexpr pbd::code_digest::site<32> combo_code{
		{0x2e49c, 0x2e4a4, 0x2e4b8, 0x2e4d0, 0x2e4e8, 0x2e4ec, 0x2e4f0, 0x2e4fc, 0x2e5c8, 0x2e5d4, 0x2e5e0, 0x2e5e4,
			0x2e670, 0x2e67c, 0x2e680, 0x2e698, 0x2e6a8, 0x2e6ac, 0x2e908, 0x2e910, 0x2e914, 0x2e91c, 0x2f198, 0x2f1a0,
			0x2f6d8, 0x2f85c, 0x2fc50, 0x2fc80, 0x2fc88, 0x2fc8c, 0x2fcec, 0x30174},
		pbd::code_digest::parse("4df37b17b244b0d38c9419eac97e0bd21d311f011c512e12068771b9863b9d87")};

	pbd::practice::punish::indicators completed_indicators(pbd::practice::native::punish_display& display, u32 now,
		bool shown)
	{
		using pbd::guest_memory::word;
		namespace punish = pbd::practice::punish;
		constexpr u32 object = pbd::replay_memory::left_wins;
		if (word(pbd::game_address::mode_object_pointer) != object)
			return display.word.completed(now, {~0u, 0, 0, 0, 0});
		const u32 remaining = word(object + 0x8c), counter = word(object + 0xb8);
		// On an idle frame the two timers alone tell us there is no native result to join to a strike.
		punish::popup::panel hud{};
		if (remaining || counter || display.word.visible())
		{
			if (!pbd::guest_code::matches(combo_code))
				return display.word.completed(now, {~0u, 0, 0, 0, 0});
			hud = {word(object + pbd::game_address::practice_combo_hits), word(object + 0x88), remaining, word(object + 0x90), counter};
		}
		const auto row = display.word.completed(now, hud);
		if ((!row.hits && row.event == punish::label::none) || !shown ||
			!punish::enabled(word(object + pbd::game_address::practice_option::attack_data), shown))
			return {};
		return row;
	}
} // namespace

// Punishment practice; nothing is judged while the player drives the dummy.
void pbd::session_runtime::frame_watch::punishment(const practice_pause_observation& pause)
{
	namespace punish = pbd::practice::punish;
	view.indicators = {};
	const bool player_drives_dummy = dummy.state == dummy_state::recording || dummy.state == dummy_state::ready;
	if (!view.fight_live || !pause.valid || player_drives_dummy)
	{
		found.punish_word.reset();
		return;
	}
	const auto& calculated = pbd::practice::native::frame_calculated();
	const auto judged = found.punish.boundary(calculated[0], calculated[1], pause.counter);
	const bool shown = pbd::practice::shown_displays(view).frame_data;
	const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
	if (!found.punish_word || found.punish_word->get().generation != generation)
	{
		try
		{
			found.punish_word.emplace().get().generation = generation;
		}
		catch (const std::bad_alloc&)
		{
			// The verdict and the fight can carry on without the word.
		}
	}
	if (found.punish_word)
	{
		found.punish_word->bind_callbacks();
		auto& display = found.punish_word->get();
		view.indicators = completed_indicators(display, pause.counter, shown);
		display.word.boundary(pause.counter, calculated[0], judged, &found.combos[0]);
		if (found.dealt[0])
			display.word.thrown(pause.counter);
	}
	if (!judged)
		return;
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
