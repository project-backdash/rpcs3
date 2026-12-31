#include "pbd_test.h"
#include "failing_allocations.h"

#include "Emu/PBD/core/input/pbd_controller_mapper.h"
#include "Emu/PBD/platform/input/pbd_controller_keyboard.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <array>
#include <utility>

using namespace pbd::controllers;
using pbd::test::check;

namespace
{
	// A keyboard and two pads, all at rest.
	std::array<source, 3> devices()
	{
		return {{{"keyboard", {}, true}, {"pad-a", {}}, {"pad-b", {}}}};
	}
} // namespace

PBD_TEST(PbdControllerMapper, KeyboardFocusGatesThePlatformBindingsAndMenuTogether)
{
	struct keyboard
	{
		mutable unsigned reads = 0;
		bool menu = true;
		bool pressed(std::string_view name) const
		{
			++reads;
			return name == "Up";
		}
		bool menu_pressed() const
		{
			++reads;
			return menu;
		}
	} keys;
	std::array<std::vector<std::string>, count> bindings;
	bindings[up] = {"Up"};
	bindings[cross] = {"Num+Enter"};
	check(pbd::platform::read_controller_keyboard(bindings, false, keys).buttons == 0 && keys.reads == 0);
	check(pbd::platform::read_controller_keyboard(bindings, true, keys).buttons == (bit(up) | bit(home)) && keys.reads == 3);
	keys.menu = false;
	check(pbd::platform::read_controller_keyboard(bindings, true, keys).buttons == bit(up));
}

PBD_TEST(PbdControllerMapper, OldSymbolsShareOneVirtualKeyAndLeavePositionBindingsAlone)
{
	pbd::platform::keyboard_bindings keys;
	keys[cross] = {"1", "K"};
	keys[circle] = {"!", "Return"};
	keys[square] = {"Scan:37:4b", "Num+Enter"};
	keys[triangle] = {"J"};
	keys[l1] = {"j"};
	pbd::platform::saved_actions saved{};
	saved[cross] = saved[circle] = saved[square] = saved[l1] = true;
	// A US layout, independent of the machine running the test. The two Enter keys use raw levels.
	const auto code = [](std::string_view name) -> std::uint8_t
	{
		if (name == "1" || name == "!")
			return '1';
		if (name == "K" || name == "Scan:37:4b")
			return 'K';
		return name == "J" || name == "j" ? 'J' : 0;
	};
	pbd::platform::remove_key_aliases(keys, saved, code);
	check(sample_keyboard(keys, [&](auto name)
			  {
				  return code(name) == '1';
			  })
			  .buttons == bit(cross));
	check(keys[circle] == std::vector<std::string>{"Return"});
	check(keys[cross] == std::vector<std::string>{"1"} && keys[square] == std::vector<std::string>{"Scan:37:4b", "Num+Enter"});
	check(keys[triangle].empty() && keys[l1] == std::vector<std::string>{"j"});
}

PBD_TEST(PbdControllerMapper, AFreshPressTakesOverAndAReleaseNever)
{
	auto inputs = devices();
	selector chosen;
	chosen.sample(inputs, true, false);
	inputs[1].value.buttons = bit(cross);
	check(chosen.sample(inputs, true, false).buttons == bit(cross), "fresh pad press reaches the next complete report");
	check(chosen.owner() == "pad-a", "fresh press claims immediately");
	inputs[2].value.buttons = bit(circle);
	check(chosen.sample(inputs, true, false).buttons == bit(circle), "second pad replaces the first whole state");
	inputs[1].value.buttons = 0;
	check(chosen.sample(inputs, true, false).buttons == bit(circle) && chosen.owner() == "pad-b", "release never claims");
	inputs[0].value.buttons = bit(square);
	check(chosen.sample(inputs, true, false).buttons == bit(square) && chosen.owner() == "keyboard", "fresh keyboard press claims");
}

PBD_TEST(PbdControllerMapper, TypingInTheChatNeverTakesThePad)
{
	auto inputs = devices();
	selector chosen("pad-b");
	chosen.sample(inputs, true, false);
	inputs[2].value.buttons = bit(circle);
	inputs[0].value.buttons = bit(square);
	check(chosen.sample(inputs, true, true).buttons == bit(circle), "chat typing does not take the pad");
	chosen.sample(inputs, true, false);
	check(chosen.owner() == "pad-b", "holding a chat key after typing never claims");

	auto keys = devices();
	selector keyboard("keyboard");
	keyboard.sample(keys, true, false);
	keys[0].value.buttons = bit(square);
	check(!keyboard.sample(keys, true, true).buttons && keyboard.owner() == "keyboard", "chat suspends the owning keyboard");
	check(keyboard.sample(keys, true, false).buttons == bit(square), "the existing owner resumes its held level after chat");
}

PBD_TEST(PbdControllerMapper, AStickTakesOverPastItsNoiseAndAgainOnlyAfterItsRest)
{
	auto inputs = devices();
	selector chosen;
	chosen.sample(inputs, true, false);
	inputs[1].value.sticks[0] = .34f;
	chosen.sample(inputs, true, false);
	check(chosen.owner() == "keyboard", "stick noise below .35 never claims");
	inputs[1].value.sticks[0] = .36f;
	chosen.sample(inputs, true, false);
	check(chosen.owner() == "pad-a", "stick past .35 claims");
	inputs[2].value.buttons = bit(start);
	chosen.sample(inputs, true, false);
	inputs[1].value.sticks[0] = .25f;
	chosen.sample(inputs, true, false);
	inputs[1].value.sticks[0] = .4f;
	chosen.sample(inputs, true, false);
	check(chosen.owner() == "pad-b", "stick stays armed until it falls below .20");
	inputs[1].value.sticks[0] = .19f;
	chosen.sample(inputs, true, false);
	inputs[1].value.sticks[0] = .36f;
	chosen.sample(inputs, true, false);
	check(chosen.owner() == "pad-a", "neutral below .20 rearms the stick");
}

PBD_TEST(PbdControllerMapper, StableDevicesKeepTheirHistoryWithoutAllocating)
{
	auto inputs = devices();
	inputs[1].id = "sdl3:controller@0123456789abcdef";
	selector chosen(inputs[1].id);
	chosen.sample(inputs, true, false);
	pbd::test::counted_allocations = 0;
	pbd::test::counting_allocations = true;
	for (unsigned i = 0; i < 32; ++i)
		chosen.sample(inputs, true, false);
	pbd::test::counting_allocations = false;
	check(std::exchange(pbd::test::counted_allocations, 0) == 0);

	chosen.sample({}, true, false);
	inputs[1].value.buttons = bit(circle);
	check(!chosen.sample(inputs, true, false).buttons, "an omitted device returns as a new connection");
}

PBD_TEST(PbdControllerMapper, AReconnectedPadNeverPressesWhatItHeld)
{
	auto inputs = devices();
	selector chosen("pad-a");
	chosen.sample(inputs, true, false);
	inputs[1].value = {bit(cross), {.36f}};
	check(chosen.sample(inputs, true, false) == inputs[1].value, "the pad plays while it is connected");
	inputs[1].value.connected = false;
	const auto unplugged = chosen.sample(inputs, true, false);
	check(unplugged.buttons == 0 && unplugged.sticks[0] == 0, "unplugging clears the report");
	inputs[1].value.connected = true;
	inputs[1].value.buttons = bit(start);
	check(chosen.sample(inputs, true, false).buttons == 0, "reconnecting with Start held does not press it");
	chosen.sample(inputs, false, false);
	check(chosen.sample(inputs, true, false).buttons == 0, "focus return with a held control stays neutral");
}

PBD_TEST(PbdControllerMapper, AControllerPlaysWithoutTheWindowsFocus)
{
	auto inputs = devices();
	selector chosen("pad-a");
	chosen.sample(inputs, false, false);
	inputs[1].value.buttons = bit(cross);
	check(chosen.sample(inputs, false, false).buttons == bit(cross), "a controller keeps working while another window has the focus");
	check(chosen.sample(inputs, true, false).buttons == bit(cross), "regaining the focus does not drop a held controller button");
}

PBD_TEST(PbdControllerMapper, ALockedDeviceKeepsThePlayer)
{
	auto inputs = devices();
	selector chosen;
	chosen.sample(inputs, true, false);
	inputs[2].value.buttons = bit(l1);
	chosen.sample(inputs, true, false, "keyboard");
	check(chosen.owner() == "keyboard", "controller lock preserves the chosen player");
}

PBD_TEST(PbdControllerMapper, ASecondPlayerTakesAnyPadButPlayerOnes)
{
	auto inputs = devices();
	selector first("pad-a"), second("");
	first.sample(inputs, true, false, "pad-a");
	second.sample(without(inputs, first.owner()), true, false);
	inputs[2].value.buttons = bit(cross);
	check(first.sample(inputs, true, false, "pad-a").buttons == 0 && first.owner() == "pad-a",
		"a locked Player 1 keeps its pad");
	const auto joined = second.sample(without(inputs, first.owner()), true, false);
	check(joined.buttons == bit(cross) && second.owner() == "pad-b",
		"another pad's fresh press takes the second player");
	inputs[1].value.buttons = bit(circle);
	check(first.sample(inputs, true, false, "pad-a").buttons == bit(circle), "Player 1 plays its own pad");
	check(second.sample(without(inputs, first.owner()), true, false).buttons == bit(cross),
		"Player 1's pad never plays the second side");
	check(without(inputs, "pad-a").size() == 2 && without(inputs, "nobody").size() == 3,
		"only Player 1's device is left out");
}

PBD_TEST(PbdControllerMapper, AButtonHeldAtTheStartCountsAfterItsRelease)
{
	auto inputs = devices();
	inputs[1].value.buttons = bit(start);
	selector chosen("pad-a");
	check(chosen.sample(inputs, true, false).buttons == 0, "held startup input is swallowed");
	inputs[1].value.buttons = 0;
	chosen.sample(inputs, true, false);
	inputs[1].value.buttons = bit(start);
	check(chosen.sample(inputs, true, false).buttons == bit(start), "release then fresh press rearms startup input");
}

PBD_TEST(PbdControllerMapper, ATaughtInputIsReadAsItWasSaved)
{
	raw_state rest{{false, false}, {0.f, -1.f}, {0}};
	auto pressed_raw = rest;
	pressed_raw.buttons[1] = true;
	layout taught{};
	taught[start] = binding{binding::button, 1};
	check(map({}, pressed_raw, taught).buttons == bit(start), "a taught Options button maps to Start");
	pressed_raw = rest;
	pressed_raw.hats[0] = 2;
	taught[right] = binding{binding::hat, 0, 2};
	pressed_raw.hats[0] = 3;
	check(map({}, pressed_raw, taught).buttons == bit(right), "a hat's diagonal keeps its direction");
	pressed_raw = rest;
	pressed_raw.axes[1] = 1.f;
	taught[r2] = binding{binding::axis, 1, 1, -1.f};
	check((map({}, pressed_raw, taught).buttons & bit(r2)) && !(map({}, rest, taught).buttons & bit(r2)), "a trigger is measured from where it rests");
	check(same_input({binding::axis, 2, 1, -1.f}, {binding::axis, 2, 1, 0.f}), "calibration never gives a raw trigger two jobs");
}

PBD_TEST(PbdControllerMapper, AButtonHasItsBitOfTheConsolesPad)
{
	check(canonical({bit(pbd::controllers::select) | bit(start) | bit(square)}) ==
			  (pbd::pad_bits::select | pbd::pad_bits::start | pbd::pad_bits::square),
		"logical actions have the canonical PS3 bits");
}

PBD_TEST(PbdControllerMapper, TheLaunchControllerWinsOverTheSavedOnes)
{
	check(initial_owner("sdl3:ps4-stick", "keyboard", "sdl3:old-pad") == "sdl3:ps4-stick",
		"the launch pad wins over stale keyboard settings");
	check(initial_owner("keyboard", "sdl3:ps4-stick", "sdl3:old-pad") == "keyboard",
		"a keyboard launch also wins over saved pads");
	check(initial_owner("", "keyboard", "sdl3:old-pad") == "keyboard", "last-used keyboard wins over the legacy saved pad");
	check(initial_owner("", "sdl3:ps4-stick", "sdl3:old-pad") == "sdl3:ps4-stick", "last-used pad wins over the legacy saved pad");
	check(initial_owner("", "", "sdl3:old-pad") == "sdl3:old-pad" && initial_owner("", "", "") == "keyboard",
		"older settings migrate only when there is no selected device");
}

PBD_TEST(PbdControllerMapper, SticksOffLeaveOnlyTheDpad)
{
	// Up held on the d-pad, the left stick pushed right and the right stick down.
	const state pad{bit(up), {1.f, 0.f, 0.f, 1.f}};
	auto on = pad;
	fold_left_stick(on);
	check(on.buttons == (bit(up) | bit(right)) && on.sticks == pad.sticks, "with the sticks on the left stick also moves");
	auto off = without_sticks(pad);
	check(off.sticks == std::array<float, 4>{}, "with the sticks off the game reads both at rest");
	fold_left_stick(off);
	check(off.buttons == bit(up), "the d-pad still moves and the left stick moves no direction");
	// SDL reports the d-pad of a pad with no gamepad mapping through a hat, and some pads through axes; taught to those, each
	// direction is a press like any button.
	const raw_state rest{{false}, {0.f, 0.f}, {0}};
	auto held = rest;
	held.hats[0] = 1;
	held.axes[1] = 1.f;
	layout dpad{};
	dpad[up] = binding{binding::hat, 0, 1};
	dpad[down] = binding{binding::axis, 1, 1};
	check(without_sticks(map({}, held, dpad)).buttons == (bit(up) | bit(down)), "a d-pad read from a hat or an axis stays");
	// An arcade stick or retro pad SDL maps with no d-pad reports its lever as the left stick: it keeps the directions.
	const auto lever = without_sticks({0, {-1.f, 1.f, 0.f, 0.f}}, true);
	check(lever.buttons == (bit(left) | bit(down)) && lever.sticks == std::array<float, 4>{},
		"a lever SDL reads as the left stick still moves, without its analog values");
	selector owner("keyboard");
	std::array<source, 2> inputs{{{"keyboard", {}, true}, {"pad", {}}}};
	owner.sample(inputs, true, false);
	inputs[1].value = without_sticks({0, {1.f, 0.f, 0.f, 0.f}});
	owner.sample(inputs, true, false);
	check(owner.owner() == "keyboard", "a stick bumped while off never takes the controller");
}

PBD_TEST(PbdControllerMapper, ThreeMovementModesKeepAvailableDirections)
{
	check(read_movement_mode("") == movement_mode::both, "missing values default to both");
	check(read_movement_mode("", false) == movement_mode::dpad, "saved Off keeps d-pad only");
	check(read_movement_mode("both") == movement_mode::both);
	check(read_movement_mode("dpad") == movement_mode::dpad);
	check(read_movement_mode("analog") == movement_mode::analog);
	check(read_movement_mode("invalid") == movement_mode::both);
	const auto directions = bit(up) | bit(down) | bit(left) | bit(right);
	const state pad{directions | bit(cross) | bit(l3) | bit(r3), {1.f, 0.f, -.7f, .8f}};
	check(movement_input(pad, movement_mode::both, false, true) == pad);
	auto analog = movement_input(pad, movement_mode::analog, false, true);
	check(analog.buttons == (bit(cross) | bit(l3) | bit(r3)), "analog ignores all d-pad directions and keeps buttons");
	check(analog.sticks == pad.sticks, "both sticks retain their values in analog mode");
	fold_left_stick(analog);
	check((analog.buttons & directions) == bit(right), "only the left stick supplies movement");
	check(movement_input(pad, movement_mode::analog, false, false) == pad, "a pad without a left stick keeps the d-pad");
	const auto digital = movement_input(pad, movement_mode::dpad, false, true);
	check(digital.buttons == pad.buttons && digital.sticks == std::array<float, 4>{});
	const auto lever = movement_input({bit(cross), {-1.f, 1.f, .8f, .9f}}, movement_mode::dpad, true, true);
	check(lever.buttons == (bit(cross) | bit(left) | bit(down)) && lever.sticks == std::array<float, 4>{});
	// Switching a held sample takes effect immediately in either direction.
	check(movement_input(pad, movement_mode::both, false, true) == pad);
	check(movement_input(pad, movement_mode::analog, false, true).buttons == (pad.buttons & ~directions));
	// Selecting stick movement leaves the physical Up button available to the HUD alone.
	const auto held = sample_movement({bit(up) | bit(cross)}, movement_mode::analog, false, true, binding{binding::hat, 0, 1});
	check(held.game.buttons == bit(cross) && held.hud_up);
	const state tilt{0, {0.f, -1.f}};
	for (auto mode : {movement_mode::analog, movement_mode::both, movement_mode::dpad})
	{
		check(!sample_movement(tilt, mode, false, true, {}).hud_up);
		check(!sample_movement(tilt, mode, true, true, {}).hud_up);
		check(!sample_movement({bit(up)}, mode, false, true, binding{binding::axis, 1, -1}).hud_up);
		check(sample_movement({bit(up)}, mode, false, true, binding{binding::button, 1}).hud_up);
	}
}
