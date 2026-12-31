#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace dummy_action = pbd::practice::dummy_action;

namespace
{
	constexpr u32 counter_hit_option = pbd::game_address::practice_option::counter_hit;
	constexpr u32 dummy_action_words = pbd::game_address::practice_option::dummy_action;

	bool on_own_port(u32 fighter)
	{
		be_t<u16> port{};
		return pbd::guest_memory::access(pbd::game_address::actor(fighter) + pbd::actor_field::port, &port, sizeof(port), false) && port == fighter;
	}

	// Writes the Dummy Action and its saved Freestyle value, and reads them back.
	bool write_dummy_actions(u32 singleton, const std::array<be_t<u32>, 2>& actions, auto on_write)
	{
		std::array<be_t<u32>, 2> written = actions, observed{};
		if (!pbd::guest_memory::access(singleton + dummy_action_words, written.data(), sizeof(written), true))
			return false;
		on_write();
		return pbd::guest_memory::access(singleton + dummy_action_words, observed.data(), sizeof(observed), false) && observed == actions;
	}
} // namespace

namespace pbd::session_runtime
{
	namespace
	{
		// The contact check reads the Counter Hit option; only replace a valid Off/On value.
		void counter_hit_write(bool on)
		{
			u32 singleton = 0, mode = 0, current = umax;
			if (!read_word(game_address::mode_object_pointer, singleton) || singleton != pbd::replay_memory::left_wins ||
				!read_word(pbd::supported_game::game_mode_address, mode) || mode != pbd::supported_game::practice_mode ||
				!read_word(singleton + counter_hit_option, current) || current > 1 || (current == 1) == on)
				return;
			be_t<u32> value = on ? 1u : 0u;
			pbd::guest_memory::access(singleton + counter_hit_option, &value, sizeof(value), true);
		}
	} // namespace
} // namespace pbd::session_runtime

bool pbd::session_runtime::fighters_linked()
{
	const auto faces = [](u32 fighter, u32 other)
	{
		u32 opponent = 0;
		return read_word(game_address::actor(fighter) + actor_field::opponent, opponent) && opponent == game_address::actor(other);
	};
	return faces(0, 1) && faces(1, 0);
}

// Guard and Counter Hit use applied contacts and a host RNG independent of game and playback random numbers.
void pbd::session_runtime::contact_watch::guard_frame(const std::array<u32, 2>& contacts, bool hit)
{
	if (!dummy.enabled)
		return;
	if (frame_advanced &&
		(escapes.reactions.guard.option != pbd::practice::guard_option::game || escapes.reactions.counter_hit.random))
	{
		pbd::practice::guard_frame now{contacts[0] != 0 || hit, contacts[1] != 0, std::nullopt};
		const auto& guard = escapes.reactions.guard;
		if (guard.needs_neutral(now))
			if (const auto floor = pbd::practice::native::read_wakeup())
				now.neutral = floor->standing;
		const auto draw = [&]
		{
			return pbd::practice::dummy_move::random(escapes.reactions.guard_rng);
		};
		escapes.reactions.guard.frame(now, draw);
		escapes.reactions.counter_hit.frame(now, draw);
	}
	// At every boundary, so a value the game wrote while paused (the saved options' restore) is put right before the next frame.
	if (escapes.reactions.counter_hit.random && escapes.reactions.counter_hit.value)
		counter_hit_write(*escapes.reactions.counter_hit.value);
}

void pbd::session_runtime::dummy_native_route::getup_guard()
{
	u32 singleton = 0, action = umax;
	if (dummy.state == dummy_state::recording || dummy.state == dummy_state::ready || !read_word(game_address::mode_object_pointer, singleton) ||
		singleton != pbd::replay_memory::left_wins || !read_word(singleton + dummy_action_words, action))
		action = umax;
	else
		action = pbd::practice::guard_action(game.route.controlled() ? game.route.action[0] : action,
			reactions.guard);
	// Movement takes the dummy's input from its port (Controller), where neutral stand-guards; the Movement dummy never
	// guards. Recorded playback also runs as Controller and keeps the guard its recording holds.
	const bool movement = action == dummy_action::controller && dummy.state != dummy_state::playing;
	const bool recording = dummy.state == dummy_state::recording && game.route.controlled() &&
	                       game.pause_valid;
	pbd::practice::native::getup_guard(game.guards, action, movement, recording);
}

auto pbd::session_runtime::practice_state::dummy_route() const -> route_request
{
	if (!dummy.enabled)
		return {};
	const bool driven = native.pause_valid &&
	                    ((reactions.wakeup_control.armed && reactions.wakeup_control.engaged) || reactions.throw_escape_control.owns() ||
							pbd::practice::dummy_move::controls_dummy(move_bank.get()) ||
							dummy.state == dummy_state::recording || dummy.state == dummy_state::playing || dummy.state == dummy_state::ready);
	return {driven, dummy.state == dummy_state::playing && movement.pause.active};
}

// The Dummy Action and its saved Freestyle value must agree while this route drives the dummy.
u32 pbd::session_runtime::dummy_native_route::route_dummy(u32 index)
{
	if (!dummy.enabled)
		return umax;
	// A rejected clock reader stops input ownership, but the independent route guards can still restore our settings.
	const auto [driven, getup] = state.dummy_route();
	u32 singleton = 0, mode = 0, page = 0;
	std::array<be_t<u32>, 2> actions{};
	const bool identified = read_word(game_address::mode_object_pointer, singleton) && read_word(pbd::supported_game::game_mode_address, mode);
	const bool same = identified && singleton == pbd::replay_memory::left_wins && mode == pbd::supported_game::practice_mode;
	const bool native = same &&
	                    read_word(singleton, page) && fighters_linked() && on_own_port(0) && on_own_port(1) &&
	                    pbd::guest_memory::access(singleton + dummy_action_words, actions.data(), sizeof(actions), false);
	const bool usable = native && page == 0 && actions[0] <= dummy_action::highest && actions[1] <= dummy_action::highest;
	// Stands in for Guard All while Guard After First Hit or Random Guard lifts it, only in the fight and while nothing
	// else drives the dummy.
	const u32 chosen = game.route.controlled() && actions[0] == game.route.written[0] ? game.route.action[0] : u32{actions[0]};
	const bool fight_runs = game.pause_valid && !game.paused && !menu.open && view.fight_live;
	const bool lifted = !driven && usable && fight_runs && pbd::practice::guard_action(chosen, reactions.guard) != chosen;
	const bool controlled = driven || lifted;
	if (!native)
	{
		// An unread actor or port does not prove the temporary action has gone away.
		if (identified && !same)
			game.route.driving = practice_route_snapshot::drive::none;
		if (!controlled)
			return umax;
	}
	else if (!controlled || !usable)
	{
		if (const auto result = release_dummy_route(index, singleton, page, actions, controlled))
			return *result;
	}
	else
	{
		if (const auto result = apply_dummy_route(index, singleton, actions, driven, getup, lifted))
			return *result;
	}
	dummy.end_playback(dummy_state::idle);
	// Offense would start its movement again at the next boundary: it stays off until SELECT+Circle or the menu
	// turns it back on.
	if (training_mode == pbd::practice::training_mode::offense)
		offense_off = true;
	view.show_notice("Choose Freestyle in the game's practice mode to control the dummy", std::chrono::seconds(4));
	dummy.log(practice_row("dummy_native_route_refused", index)
			.integer("mode", mode)
			.integer("page", page)
			.line());
	return umax;
}

std::optional<u32> pbd::session_runtime::dummy_native_route::release_dummy_route(
	u32 index, u32 singleton, u32 page, std::array<be_t<u32>, 2>& actions, bool controlled)
{
	bool known = true;
	if (game.route.controlled())
	{
		// Restore only fields still holding what the route wrote. A choice made in the game's menu wins.
		const auto written = game.route.written;
		bool changed = false;
		for (u32 field = 0; field < 2; ++field)
			if (actions[field] == written[field])
			{
				actions[field] = game.route.action[field];
				changed = true;
			}
		const bool restored_action = !changed || write_dummy_actions(singleton, actions, [] {});
		if (restored_action)
			game.route.driving = practice_route_snapshot::drive::none;
		dummy.log(practice_row("dummy_native_route", index)
				.boolean("controlled", false)
				.integer("action", u32{actions[0]})
				.integer("freestyle", u32{actions[1]})
				.line());
		if (!restored_action)
		{
			known = false;
			view.show_notice("Couldn't restore the dummy's setting\tRestart Practice to fix it", std::chrono::seconds(4));
			dummy.log(practice_row("dummy_native_route_refused", index)
					.string("reason", "restore_readback")
					.line());
		}
	}
	if (!controlled)
		return known && page == 0 && actions[0] <= dummy_action::highest ? u32{actions[0]} : static_cast<u32>(umax);
	return std::nullopt;
}

// The Dummy Action the dummy runs this frame under, and its Freestyle value: Standing while a guard is lifted, a landing tech,
// the player's own while the game gets the dummy up from a hit, the guard a movement after a contact ends in, or else
// Controller. That one reads the same held/rising table populated by the ordinary input latch; the other actions bypass it.
std::array<u32, 2> pbd::session_runtime::dummy_native_route::dummy_route_actions(bool getup, bool lifted)
{
	if (lifted)
		return {dummy_action::standing, dummy_action::standing};
	if (const auto tech = reactions.wakeup_control.native_action())
		return {*tech, *tech};
	const bool escaping = reactions.throw_escape_control.owns();
	if (getup && !reactions.wakeup_control.engaged && !escaping)
	{
		const auto own = [&](u32 action)
		{
			return pbd::practice::movement::getup_action(pbd::practice::guard_action(action, reactions.guard));
		};
		return {own(game.route.action[0]), own(game.route.action[1])};
	}
	const bool moves_after_contact = dummy.state == dummy_state::playing && dummy.once &&
	                                 dummy.movement_started && offense.reaction.kind == pbd::practice::after_contact::movement;
	if (!getup && !escaping && moves_after_contact)
		if (const auto guard = pbd::practice::movement::reaction_guard_action(offense.reaction.input))
			return {*guard, *guard};
	return {dummy_action::controller, dummy_action::controller};
}

std::optional<u32> pbd::session_runtime::dummy_native_route::apply_dummy_route(
	u32 index, u32 singleton, std::array<be_t<u32>, 2>& actions, bool driven, bool getup, bool lifted)
{
	if (!game.route.controlled())
		game.route.action = {u32{actions[0]}, u32{actions[1]}};
	else
	{
		const auto written = game.route.written;
		for (u32 field = 0; field < 2; ++field)
			if (actions[field] != written[field])
				game.route.action[field] = actions[field];
	}
	const auto driving = getup ? practice_route_snapshot::drive::getup : practice_route_snapshot::drive::controlled;
	// The saved Freestyle value agrees, or the game's pause and resume would silently stop a recording.
	const auto target = dummy_route_actions(getup, lifted);
	actions = {target[0], target[1]};
	const bool changed = game.route.driving != driving || game.route.written != target;
	if (write_dummy_actions(singleton, actions, [&]
			{
				// A readback failure can still leave both temporary words in the game.
				game.route.driving = driving;
				game.route.written = target;
			}))
	{
		if (changed)
			dummy.log(practice_row("dummy_native_route", index)
					.boolean("controlled", true)
					.boolean("getup", getup)
					.integer("action", target[0])
					.integer("freestyle", target[1])
					.line());
		return target[0];
	}
	// A lifted guard is never worth stopping anything of the player's for: the next boundary tries it again.
	if (!driven)
		return umax;
	return std::nullopt;
}
