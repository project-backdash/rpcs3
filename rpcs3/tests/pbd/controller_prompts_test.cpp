#include "pbd_test.h"

#include "Emu/PBD/platform/display/pbd_controller_glyphs.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

using namespace pbd::controllers;
using pbd::test::check;

PBD_TEST(PbdControllerPrompts, AnUnknownDirectionDoesNotNameRight)
{
	pbd::controllers::display d{};
	d.active = true;
	d.family = "xbox";
	d.bindings[pbd::controllers::right] = "cross";
	check(prompt_tokens("dpad:x", d) == std::vector<std::string>{"dpad:x"});
	d.family = "keyboard";
	d.keys[pbd::controllers::right] = "R";
	check(glyph_label("dpad:x", d).empty());
}

PBD_TEST(PbdControllerPrompts, AButtonIsNamedAsOnTheControllerInUse)
{
	display screen;
	screen.active = true;
	screen.family = "switch";
	check(glyph_label("cross", screen) == "B" && glyph_label("circle", screen) == "A", "Switch prompts name the physical positions");
	screen.family = "steamdeck";
	check(glyph_label("l1", screen) == "L1" && glyph_label("cross", screen) == "A", "Steam Deck prompts keep its shoulders");
	screen.family = "keyboard";
	screen.keys[cross] = "J";
	screen.keys[l3] = "F";
	check(glyph_label("cross", screen) == "J" && glyph_label("l3", screen) == "F", "keyboard prompts use the configured names");
	screen.family = "numbers";
	check(glyph_label("square", screen) == "1" && glyph_label("cross", screen) == "3", "arcade stick attack-number prompts");
	screen.family = "playstation";
	screen.button_type = "ps4";
	check(glyph_label("start", screen) == "OPTIONS" && glyph_label("select", screen) == "SHARE", "DualShock 4 system buttons");
	screen.button_type = "ps5";
	check(glyph_label("start", screen) == "OPTIONS" && glyph_label("select", screen) == "CREATE", "DualSense system buttons");
	for (const auto type : {"ps3", "arcade"})
	{
		screen.button_type = type;
		check(glyph_label("start", screen) == "START" && glyph_label("select", screen) == "SELECT", "PS3 and sticks name START/SELECT");
	}
	screen.family = "xbox";
	screen.button_type.clear();
	check(glyph_label("start", screen) == "Menu" && glyph_label("select", screen) == "View", "Xbox system buttons are named");
	screen.family = "keyboard";
	screen.keys[start] = "Return";
	check(glyph_label("start", screen) == "Enter", "the keyboard names Enter");
}

PBD_TEST(PbdControllerPrompts, AMissingPadShowsNoKeyboardKeys)
{
	const auto missing = device_display("sdl3:missing-stick", false);
	check(!missing.active && missing.family == "playstation" && glyph_label("start", missing).empty(),
		"a missing pad cannot publish active keyboard keycaps");
	check(device_display("keyboard", true).family == "keyboard" && device_display("other-stick", true).family == "playstation",
		"only the actual keyboard selects keyboard prompts");
}

PBD_TEST(PbdControllerPrompts, ATaughtInputIsShownWhereThePlayerPutIt)
{
	layout defaults{};
	for (unsigned i = 0; i < count; ++i)
		defaults[i] = binding{binding::button, i};
	layout taught{};
	taught[cross] = defaults[l1];
	taught[start] = defaults[r1];
	taught[up] = defaults[triangle];
	taught[r3] = binding{binding::button, 31};
	display pad;
	pad.active = true;
	pad.family = "playstation";
	pad.button_type = "ps4";
	pad.bindings = prompt_bindings(defaults, taught);
	check(prompt_tokens("cross", pad) == std::vector<std::string>{"l1"}, "Restart names the shoulder taught as Cross");
	check(prompt_tokens("start", pad) == std::vector<std::string>{"r1"}, "Menu names the shoulder taught as Start");
	check(prompt_tokens("l1", pad) == std::vector<std::string>{"key:Unbound"}, "a consumed default no longer claims its old job");
	check(prompt_tokens("dpad:udlr", pad) == std::vector<std::string>{"triangle", "down", "left", "right"},
		"Wall Restart names the taught direction and retains the other d-pad directions");
	check(glyph_label(prompt_tokens("r3", pad).front(), pad) == "Button 32", "an unknown raw button keeps its physical number");
	check(glyph_label("select", pad) == "SHARE" && glyph_label("circle", pad).empty(), "DS4 uses Share and face sprites");
	check(glyph_label("touchpad", pad) == "Touchpad", "a taught touchpad button has a visible name");
	const auto unknown = prompt_bindings({}, taught);
	check(unknown[circle] == "key:Unbound" && unknown[cross] == "key:Button 5",
		"Other pads name only the inputs they actually map");
	pad.button_type = "arcade";
	pad.bindings = prompt_bindings(defaults, {});
	check(glyph_label("start", pad) == "START" && prompt_tokens("dpad:udlr", pad) == std::vector<std::string>{"dpad:udlr"},
		"Other sticks keep Start, face and d-pad sprites without a keyboard fallback");
}

PBD_TEST(PbdControllerPrompts, ThePromptsFollowTheDeviceLastPressed)
{
	std::array<std::string, count> taught{};
	taught[start] = "r1";
	std::array<source, 3> inputs{{{"keyboard", {}, true}, {"ps4-stick", {}}, {"xbox-pad", {}}}};
	selector owner("ps4-stick");
	owner.sample(inputs, true, false);
	const auto show = [&]
	{
		auto shown = device_display(owner.owner(), true);
		if (shown.device == "xbox-pad")
			shown.family = "xbox";
		if (shown.family == "playstation")
		{
			shown.button_type = "ps4";
			shown.bindings = taught;
		}
		shown.keys[start] = "Return";
		shown.keys[cross] = "K";
		shown.keys[pbd::controllers::select] = "Tab";
		return shown;
	};
	check(glyph_label("circle", show()).empty(), "an idle selected PS4 stick keeps its face glyphs");
	inputs[0].value.buttons = bit(cross);
	owner.sample(inputs, true, false);
	check(glyph_label("cross", show()) == "K" && glyph_label("start", show()) == "Enter" && glyph_label("select", show()) == "Tab",
		"a fresh keyboard press shows the bound gameplay keys");
	inputs[1].value.buttons = bit(start);
	owner.sample(inputs, true, false);
	check(prompt_tokens("start", show()) == std::vector<std::string>{"r1"}, "a PS4 press restores its own taught prompts live");
	inputs[2].value.buttons = bit(start);
	owner.sample(inputs, true, false);
	check(show().family == "xbox" && glyph_label("start", show()) == "Menu", "an Xbox press changes the family live");
	inputs[2].value.buttons = 0;
	owner.sample(inputs, true, false);
	check(show().family == "xbox", "releasing a pad does not restore stale keyboard prompts");
}

PBD_TEST(PbdControllerPrompts, AttacksSitOnTheFaceButtonsPressed)
{
	using positions = std::array<std::uint8_t, 4>;
	layout defaults{};
	for (unsigned i = 0; i < count; ++i)
		defaults[i] = binding{binding::button, i};
	display pad;
	pad.active = true;
	pad.family = "playstation";
	pad.bindings = prompt_bindings(defaults, {});
	check(attack_face_positions(pad) == positions{0, 1, 2, 3}, "untaught attacks 1-4 sit left, top, bottom and right");
	pad.family = "xbox";
	check(attack_face_positions(pad) == positions{0, 1, 2, 3}, "Xbox X, Y, A and B sit where Square, Triangle, Cross and Circle do");

	layout swapped{};
	swapped[square] = defaults[circle];
	swapped[circle] = defaults[square];
	pad.bindings = prompt_bindings(defaults, swapped);
	check(attack_face_positions(pad) == positions{3, 1, 2, 0}, "a taught attack lights the face button pressed for it");

	layout shoulder{};
	shoulder[cross] = defaults[r1];
	pad.bindings = prompt_bindings(defaults, shoulder);
	check(!attack_face_positions(pad), "an attack taught off the diamond keeps the plain diamond");

	pad.bindings = prompt_bindings(defaults, {});
	pad.button_type = "arcade";
	check(!attack_face_positions(pad), "an arcade stick's rows are not a diamond");
	pad.button_type = {};
	pad.family = "keyboard";
	check(!attack_face_positions(pad), "keyboard keys are not a diamond");
	pad.family = "playstation";
	pad.active = false;
	check(!attack_face_positions(pad), "no controller, no face buttons");
}

namespace
{
	struct restore_display
	{
		display old = read_display();
		~restore_display()
		{
			publish(std::move(old));
		}
	};
} // namespace

PBD_TEST(PbdControllerPrompts, ReplayCanReadTheActiveFlagWithoutCopyingPromptText)
{
	restore_display saved;
	for (bool active : {true, false})
	{
		publish(device_display(std::string(256, 'a'), active));
		check(display_active() == active);
	}
}

PBD_TEST(PbdControllerPrompts, AStationaryCostumePanelCanObserveAPadChange)
{
	restore_display saved;
	auto owner = device_display("pad", true);
	publish(owner);
	const auto before = display_revision();
	publish(owner);
	check(display_revision() == before);
	owner.family = "xbox";
	publish(owner);
	check(display_revision() == before + 1 && read_display().family == "xbox");
}

PBD_TEST(PbdControllerPrompts, AControllerChangeWaitsForTheNextPracticeFrame)
{
	restore_display saved;
	publish(device_display("first", true));
	const auto frame = read_display();
	auto next = device_display("second", true);
	next.family = "xbox";
	const auto family = [](const display& pad)
	{
		return pad.family;
	};
	const auto prompts = with_display(&frame, family);
	publish(std::move(next));
	check(prompts == "playstation" && with_display(&frame, family) == prompts);
	check(with_display(nullptr, family) == "xbox");
}
