#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_clip_button.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

using namespace pbd::clips;
using pbd::test::check;
namespace pad = pbd::controllers;

namespace
{
	// A Sony pad read without SDL's mapping: raw buttons 0-13 in the backend's Sony order, Select at 8, Start at 9, Home at
	// 12 and the touchpad click at 13.
	pad::layout sony_layout()
	{
		pad::layout value;
		constexpr std::array<unsigned, 14> order{pad::square, pad::cross, pad::circle, pad::triangle, pad::l1, pad::r1, pad::l2, pad::r2,
			pad::select, pad::start, pad::l3, pad::r3, pad::home, pad::touchpad};
		for (unsigned i = 0; i < order.size(); ++i)
			value[order[i]] = pad::binding{pad::binding::button, i};
		return value;
	}
} // namespace

PBD_TEST(PbdClipButton, ATapSavesOnceAndAHoldRecords)
{
	gesture button;
	check(button.update(true, 0) == action::none && button.update(true, 2000) == action::none, "a button already held at startup is not a new press");
	button.update(false, 2001);
	button.update(true, 2100);
	check(button.update(false, 2200) == action::save, "a short Create press saves the buffer");
	button.update(true, 2300);
	check(button.update(true, 3300) == action::record, "a one-second hold starts or stops recording");
	check(button.update(true, 4300) == action::none && button.update(false, 4400) == action::none, "a hold fires once and never saves on release");
	int saves = 0;
	for (std::uint64_t now = 5000; now < 5600; now += 10)
		saves += button.update(true, now) == action::save;
	saves += button.update(false, 5600) == action::save;
	saves += button.update(false, 5700) == action::save;
	check(saves == 1, "one press saves one clip, however many samples it lasts");
}

PBD_TEST(PbdClipButton, AnUnknownChoiceIsThePadsCaptureButton)
{
	check(parse_pad_button("home").source == pad_source::home, "Home keeps its meaning");
	const auto raw = parse_pad_button("button-8");
	check(raw.source == pad_source::raw && raw.index == 8, "a raw button keeps its number");
	for (const auto text : {"create", "share", "touchpad", "", "capture", "button-", "button-x", "button-8x"})
		check(parse_pad_button(text).source == pad_source::capture,
			"the Create default, the older Share and Touchpad and anything unknown are the pad's own capture button");
}

PBD_TEST(PbdClipButton, SelectStartAndTheTouchpadNeverSaveAClip)
{
	const auto defaults = sony_layout();
	const pad::layout untaught{};
	pad::raw_state state;
	state.buttons.assign(16, false);
	const auto sample = [&](const pad_button& choice, std::uint32_t buttons, bool misc1 = false, bool versus = false)
	{
		return pressed(choice, {state, defaults, untaught, buttons, misc1, versus, {}});
	};
	const pad_button capture{};
	check(!sample(capture, pad::bit(pad::select)) && !sample(capture, pad::bit(pad::select) | pad::bit(pad::circle)),
		"Select, held alone or in a Practice chord, never saves");
	check(!sample(capture, pad::bit(pad::start)) && !sample(capture, pad::bit(pad::home)), "neither do Start and Home");
	check(sample(capture, 0, true) && !sample(capture, pad::bit(pad::touchpad)), "the capture button is MISC1 alone, never the touchpad click");
	pad::layout share_as_select{};
	share_as_select[pad::select] = pad::binding{pad::binding::button, 15};
	const auto misc1_on_15 = [&](const pad_button& choice, const pad::layout& taught)
	{
		return pressed(choice, {state, defaults, taught, 0, true, false, pad::binding{pad::binding::button, 15}});
	};
	check(!misc1_on_15(capture, share_as_select) && misc1_on_15(capture, untaught),
		"a Share button the player taught as a game button is that button and saves nothing");
	check(sample({pad_source::home}, pad::bit(pad::home)) && !sample({pad_source::home}, pad::bit(pad::home), false, true),
		"Home saves, except in a match, where it is the game's Start");
	for (const auto text : {"create", "share", "touchpad", "home", ""})
		check(!sample(parse_pad_button(text), pad::bit(pad::touchpad)),
			"no clip choice saves on the touchpad click, which the game keeps as Select or Start");
}

PBD_TEST(PbdClipButton, ARawChoiceCanShareActionsButRespectsSelectAndStart)
{
	const auto defaults = sony_layout();
	const pad::layout untaught{};
	pad::raw_state state;
	state.buttons.assign(16, false);
	const auto raw_pressed = [&](unsigned index, bool versus = false, const pad::layout& taught = {})
	{
		state.buttons.assign(16, false);
		state.buttons[index] = true;
		return pressed({pad_source::raw, index}, {state, defaults, taught, 0, false, versus, {}});
	};
	check(!raw_pressed(8) && !raw_pressed(9), "a raw button that is Select or Start is refused");
	check(!raw_pressed(13), "so is the raw touchpad click, which the game gets as Select or Start");
	check(raw_pressed(12) && !raw_pressed(12, true), "raw Home saves, except in a match");
	check(raw_pressed(3) && raw_pressed(15), "any other raw button is the player's choice");
	pad::layout moved_select{};
	moved_select[pad::select] = pad::binding{pad::binding::button, 15};
	check(raw_pressed(8, false, moved_select) && !raw_pressed(15, false, moved_select), "Select follows the button the player taught it");
	pad::layout retaught{};
	retaught[pad::cross] = pad::binding{pad::binding::button, 8};
	check(raw_pressed(8, false, retaught), "a button taught another job is no longer Select");
	check(reaches_select_or_start(jobs_of(defaults, untaught, 9), false) && !raw_pressed(9, false, retaught), "Start keeps its button");
}

PBD_TEST(PbdClipButton, HomeHasOnlyOneOwnerAfterMapping)
{
	const auto defaults = sony_layout();
	pad::layout taught{};
	const auto home = [&](const char* setting, unsigned index, bool saves)
	{
		const auto choice = parse_pad_button(setting);
		pad::raw_state state;
		state.buttons.assign(16, false);
		state.buttons[index] = true;
		check(pressed(choice, {state, defaults, taught, pad::bit(pad::home), false, false, {}}) == saves);
		check(home_opens_menu(choice, defaults, taught, false, true) == !saves);
		check(home_opens_menu(choice, defaults, taught, false, false));
		check(!home_opens_menu(choice, defaults, taught, true, true));
		check(!home_opens_menu(choice, defaults, taught, true, false));
	};
	home("home", 12, true);
	home("button-12", 12, true);
	home("button-15", 12, false);
	taught[pad::home] = pad::binding{pad::binding::button, 15};
	home("button-12", 15, false);
	home("button-15", 15, true);
}

PBD_TEST(PbdClipButton, AControllerPressSavesOnlyInAShownGame)
{
	using namespace pbd::held_presentation;
	lifecycle game{purpose::none};
	check(pad_press_counts(game.can_show(), game.parked(), true), "a shown game saves on a controller press, focused or not");
	check(!pad_press_counts(game.can_show(), game.parked(), false), "a hidden or minimized game does not");
	lifecycle standby{purpose::match};
	check(!pad_press_counts(standby.can_show(), standby.parked(), true), "a standby waiting for its match saves nothing");
	standby.park(true);
	check(!pad_press_counts(standby.can_show(), standby.parked(), true), "nor does a parked one");
	check(standby.bound(purpose::match, false), "the standby is activated");
	standby.park(false);
	standby.play(0);
	check(pad_press_counts(standby.can_show(), standby.parked(), true), "the activated game saves like any shown game");
}

PBD_TEST(PbdClipButton, AClipButtonShowsAsItsPrintOnThePad)
{
	const pad::layout none{};
	const auto name = [&](std::string_view choice, pad_buttons buttons, bool versus = false)
	{
		return prompt_name(parse_pad_button(choice), buttons, none, none, versus);
	};
	check(name("create", {"playstation", true}) == "Mute", "the default button is a DualSense's Mute button, never its touchpad");
	check(name("create", {"xbox", true}) == "Share", "an Xbox pad's Share button");
	check(name("create", {"switch", true}) == "Capture", "a Switch pad's Capture button");
	check(name("create", {"steamdeck", true}) == "...", "a Steam Deck's Quick Access button, by its print");
	check(name("create", {"xbox", false}).empty() && name("create", {"playstation", false}).empty(),
		"a pad without MISC1, a DualShock 4 or a stick among them, has no clip button to show");
	for (const auto older : {"share", "touchpad"})
		check(name(older, {"playstation", true}) == "Mute" && name(older, {"playstation", false}).empty(),
			"the older Share and Touchpad choices are the default button");
	check(name("home", {"playstation"}) == "PS" && name("home", {"xbox"}) == "Home", "Home by its name on the pad");
	check(name("home", {"xbox"}, true).empty(), "in a match Home is the game's Start, so it is no clip button");
}

PBD_TEST(PbdClipButton, ARawClipButtonShowsItsJobOrItsNumber)
{
	const pad::layout none{};
	const auto sony = sony_layout();
	const auto name = [&](std::string_view choice, bool versus = false)
	{
		return prompt_name(parse_pad_button(choice), {"playstation"}, sony, none, versus);
	};
	check(name("button-10") == "{l3}", "a picked button shows as the glyph of its job");
	check(name("button-8").empty() && name("button-13").empty(),
		"a button the game gets as Select or Start is no clip button");
	check(name("button-12") == "PS" && name("button-12", true).empty(),
		"a raw Home is Home outside a match");
	check(name("button-15") == "Button 16", "a button without a job shows its number");
	pad::layout dpad = sony;
	dpad[pad::up] = pad::binding{pad::binding::button, 14};
	check(prompt_name(parse_pad_button("button-14"), {"playstation"}, dpad, none, false) == "{dpad:u}", "a direction button shows its arrow");
}

PBD_TEST(PbdClipButton, ATaughtActionNamesARawChoiceAndReservesAutomaticCapture)
{
	pad::layout taught{};
	taught[pad::cross] = pad::binding{pad::binding::button, 10};
	check(prompt_name(parse_pad_button("button-10"), {"playstation"}, sony_layout(), taught, false) == "{cross}", "a taught job wins");
	check(!misc1_free(taught, pad::binding{pad::binding::button, 10}) && misc1_free(taught, std::nullopt),
		"a MISC1 the player taught a game job is no clip button");
}
