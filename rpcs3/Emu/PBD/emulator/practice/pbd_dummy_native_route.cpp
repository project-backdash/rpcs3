#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace
{
	// Within the game's Practice object: the Counter Hit option, and the Dummy Action followed by its saved Freestyle value.
	constexpr u32 counter_hit_option = 0x30, dummy_action_words = 0x6c;
} // namespace

// The contact check reads the Counter Hit option; only replace a valid Off/On value.
void pbd::session_runtime::practice_steps::practice_counter_hit_write(bool on)
{
	u32 singleton = 0, mode = 0, current = umax;
	if (!read_word(game_address::mode_object_pointer, singleton) || singleton != pbd::replay_memory::left_wins || !read_word(pbd::supported_game::game_mode_address, mode) || mode != 10 ||
		!read_word(singleton + counter_hit_option, current) || current > 1 || (current == 1) == on)
		return;
	be_t<u32> value = on ? 1u : 0u;
	vm::try_access(singleton + counter_hit_option, &value, sizeof(value), true);
}

// Guard and Counter Hit use applied contacts and a host RNG independent of game and playback random numbers.
void pbd::session_runtime::practice_steps::practice_guard_frame(const std::array<u32, 2>& contacts, bool hit)
{
	if (!practice.dummy.enabled)
		return;
	if (practice.frame_advanced &&
		(practice.reactions.guard.option != pbd::practice::guard_option::game || practice.reactions.counter_hit.random))
	{
		const auto floor = pbd::practice::native::read_wakeup();
		const pbd::practice::guard_frame now{contacts[0] != 0 || hit, contacts[1] != 0,
			floor ? std::optional<bool>(floor->standing) : std::nullopt};
		const auto draw = [&]
		{
			return pbd::practice::dummy_move::random(practice.reactions.guard_rng);
		};
		practice.reactions.guard.frame(now, draw);
		practice.reactions.counter_hit.frame(now, draw);
	}
	// At every boundary, so a value the game wrote while paused (the saved options' restore) is put right before the next frame.
	if (practice.reactions.counter_hit.random && practice.reactions.counter_hit.value)
		practice_counter_hit_write(*practice.reactions.counter_hit.value);
}

void pbd::session_runtime::practice_steps::practice_getup_guard()
{
	u32 singleton = 0, action = umax;
	if (practice.dummy.state == dummy_state::recording || practice.dummy.state == dummy_state::ready ||
		!read_word(game_address::mode_object_pointer, singleton) || singleton != pbd::replay_memory::left_wins || !read_word(singleton + dummy_action_words, action))
		action = umax;
	else
		action = pbd::practice::guard_action(practice.native.route.controlled ? practice.native.route.action[0] : action,
			practice.reactions.guard);
	// Movement takes the dummy's input from its port (Controller), where neutral stand-guards; the Movement dummy never
	// guards. Recorded playback also runs as Controller and keeps the guard its recording holds.
	const bool movement = action == pbd::practice::movement_action && practice.dummy.state != dummy_state::playing;
	const bool recording = practice.dummy.state == dummy_state::recording && practice.native.route.controlled &&
	                       practice.native.pause_valid;
	pbd::practice::native::getup_guard(practice.native.guards, action, movement, recording);
}

auto pbd::session_runtime::practice_state::dummy_route() const -> route_request
{
	if (!dummy.enabled)
		return {};
	const bool driven = native.pause_valid &&
		((reactions.wakeup_control.armed && reactions.wakeup_control.engaged) || reactions.throw_escape_control.owns() ||
			pbd::practice::dummy_move::controls_dummy(move_bank.get()) || lessons.controls_dummy() ||
			dummy.state == dummy_state::recording || dummy.state == dummy_state::playing || dummy.state == dummy_state::ready);
	return {driven, dummy.state == dummy_state::playing && !dummy.preview && movement.pause.active};
}

// The Dummy Action and its saved Freestyle value must agree while this route drives the dummy.
u32 pbd::session_runtime::practice_steps::practice_dummy_route(u32 index)
{
	if (!practice.dummy.enabled)
		return umax;
	// A rejected clock reader stops input ownership, but the independent route guards can still restore our settings.
	const auto [driven, getup] = practice.dummy_route();
	u32 singleton = 0, mode = 0, page = 0;
	u32 p1_link = 0, p2_link = 0;
	be_t<u16> p1_port{}, p2_port{};
	std::array<be_t<u32>, 2> actions{};
	const bool native = read_word(game_address::mode_object_pointer, singleton) && singleton == pbd::replay_memory::left_wins &&
	                    read_word(pbd::supported_game::game_mode_address, mode) && mode == 10 &&
	                    read_word(singleton, page) &&
	                    read_word(game_address::actor(0) + pbd::replay_memory::actor_opponent, p1_link) && p1_link == game_address::actor(1) &&
	                    read_word(game_address::actor(1) + pbd::replay_memory::actor_opponent, p2_link) && p2_link == game_address::actor(0) &&
	                    vm::try_access(game_address::actor(0) + game_address::actor_port, &p1_port, sizeof(p1_port), false) && p1_port == 0u &&
	                    vm::try_access(game_address::actor(1) + game_address::actor_port, &p2_port, sizeof(p2_port), false) && p2_port == 1u &&
	                    vm::try_access(singleton + dummy_action_words, actions.data(), sizeof(actions), false);
	// Stands in for Guard All while Guard After First Hit or Random Guard lifts it, only in the fight and while nothing
	// else drives the dummy.
	const u32 chosen = practice.native.route.controlled && actions[0] == practice.native.route.written[0] ? practice.native.route.action[0] : u32{actions[0]};
	const bool lifted = !driven && native && page == 0 && actions[0] <= 10u && actions[1] <= 10u && practice.native.pause_valid &&
	                    !practice.native.paused && !practice.menu.open && practice.view.fight_live &&
	                    pbd::practice::guard_action(chosen, practice.reactions.guard) != chosen;
	const bool controlled = driven || lifted;
	if (!native)
	{
		practice.native.route.controlled = false;
		practice.native.route.getup = false;
		if (!controlled)
			return umax;
	}
	else if (!controlled || page != 0 || actions[0] > 10u || actions[1] > 10u)
	{
		if (const auto result = release_dummy_route(index, singleton, page, actions, controlled))
			return *result;
	}
	else
	{
		if (const auto result = apply_dummy_route(index, singleton, actions, driven, getup, lifted))
			return *result;
	}
	practice.dummy.state = dummy_state::idle;
	if (practice.lessons.controls_dummy())
		practice.lessons.finish("not_ready");
	practice.dummy.preview = false;
	practice.dummy.once = false;
	// Offense would start its movement again at the next boundary: it stays off until SELECT+Circle or the menu
	// turns it back on.
	if (practice.training_mode == pbd::practice::training_mode::offense)
		practice.offense.movement_off = true;
	practice.show_notice("Choose Freestyle in the game's practice mode to control the dummy", std::chrono::seconds(4));
	practice_dummy_log(fmt::format("{\"type\":\"dummy_native_route_refused\",\"boundary\":%u,\"mode\":%u,\"page\":%u}\n", index, mode, page));
	return umax;
}

std::optional<u32> pbd::session_runtime::practice_steps::release_dummy_route(u32 index, u32 singleton, u32 page, std::array<be_t<u32>, 2>& actions, bool controlled)
{
	bool known = true;
	if (practice.native.route.controlled)
	{
		// Restore only fields still holding what the route wrote. A choice made in the game's menu wins.
		const auto written = practice.native.route.written;
		bool changed = false;
		for (u32 field = 0; field < 2; ++field)
			if (actions[field] == written[field])
			{
				actions[field] = practice.native.route.action[field];
				changed = true;
			}
		std::array<be_t<u32>, 2> observed{};
		const bool restored_action = !changed || (vm::try_access(singleton + dummy_action_words, actions.data(), sizeof(actions), true) &&
													 vm::try_access(singleton + dummy_action_words, observed.data(), sizeof(observed), false) && observed == actions);
		practice.native.route.controlled = false;
		practice.native.route.getup = false;
		practice_dummy_log(fmt::format("{\"type\":\"dummy_native_route\",\"boundary\":%u,\"controlled\":false,\"action\":%u,\"freestyle\":%u}\n", index, u32{actions[0]}, u32{actions[1]}));
		if (!restored_action)
		{
			known = false;
			practice.show_notice("Couldn't restore the dummy's setting\tRestart Practice to fix it", std::chrono::seconds(4));
			practice_dummy_log(fmt::format("{\"type\":\"dummy_native_route_refused\",\"boundary\":%u,\"reason\":\"restore_readback\"}\n", index));
		}
	}
	if (!controlled)
		return known && page == 0 && actions[0] <= 10u ? u32{actions[0]} : static_cast<u32>(umax);
	return std::nullopt;
}

std::optional<u32> pbd::session_runtime::practice_steps::apply_dummy_route(u32 index, u32 singleton, std::array<be_t<u32>, 2>& actions, bool driven, bool getup, bool lifted)
{
	if (!practice.native.route.controlled)
		practice.native.route.action = {u32{actions[0]}, u32{actions[1]}};
	else
	{
		const auto written = practice.native.route.written;
		for (u32 field = 0; field < 2; ++field)
			if (actions[field] != written[field])
				practice.native.route.action[field] = actions[field];
	}
	// The game's action 10 reads the same held/rising table populated by the ordinary input latch; the other actions
	// bypass it. Keep the saved Freestyle value consistent so native pause/resume cannot silently stop a recording.
	const bool was_controlled = practice.native.route.controlled, was_getup = practice.native.route.getup;
	practice.native.route.getup = getup;
	std::array<u32, 2> target{10, 10};
	if (lifted)
		target = {pbd::practice::standing_action, pbd::practice::standing_action};
	else if (const auto tech = practice.reactions.wakeup_control.native_action())
		target = {*tech, *tech};
	else if (getup && !practice.reactions.wakeup_control.engaged && !practice.reactions.throw_escape_control.owns())
		target = {pbd::practice::movement::getup_action(pbd::practice::guard_action(practice.native.route.action[0], practice.reactions.guard)),
			pbd::practice::movement::getup_action(pbd::practice::guard_action(practice.native.route.action[1], practice.reactions.guard))};
	else if (!getup && !practice.reactions.throw_escape_control.owns() && practice.dummy.state == dummy_state::playing &&
	         practice.dummy.once && !practice.dummy.preview && practice.movement.started &&
	         practice.offense.after == pbd::practice::after_contact::movement)
	{
		if (const auto action = pbd::practice::movement::reaction_guard_action(practice.offense.reaction_input))
			target = {*action, *action};
	}
	actions = {target[0], target[1]};
	std::array<be_t<u32>, 2> observed{};
	if (vm::try_access(singleton + dummy_action_words, actions.data(), sizeof(actions), true) &&
		vm::try_access(singleton + dummy_action_words, observed.data(), sizeof(observed), false) &&
		observed == actions)
	{
		if (!was_controlled || was_getup != getup || practice.native.route.written != target)
			practice_dummy_log(fmt::format("{\"type\":\"dummy_native_route\",\"boundary\":%u,\"controlled\":true,\"getup\":%s,\"action\":%u,\"freestyle\":%u}\n",
				index, json_bool(getup), target[0], target[1]));
		practice.native.route.controlled = true;
		practice.native.route.written = target;
		return target[0];
	}
	practice.native.route.getup = was_getup;
	// A lifted guard is never worth stopping anything of the player's for: the next boundary tries it again.
	if (!driven)
		return umax;
	return std::nullopt;
}
