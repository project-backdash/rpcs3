#include "pbd_test.h"
#include "settings_menu_fixture.h"

#include "Emu/PBD/core/display/pbd_settings_controller.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/display/pbd_settings_layout.h"
#include "Emu/PBD/core/display/pbd_settings_view.h"
#include "Emu/PBD/core/input/pbd_button_layout.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <cstdint>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

using namespace pbd::settings_menu;
using pbd::test::at;
using pbd::test::check;
using pbd::test::sample_model;

namespace
{
	// Settings' Controls page is the launcher's Button Layout: the controller, the game's actions in the launcher's Button Layout order with the
	// buttons that do them, Reset to default and Back, in one column.
	model controls_model()
	{
		auto m = sample_model();
		m.current.input.device = m.start.input.device = "keyboard";
		m.controllers = {{"keyboard", "Keyboard"}, {"pad:test", "Arcade stick"}};
		return m;
	}

	// The menu open on the Controls page with `focus` on row `row_index`, and that row waiting for its button: Cross pressed on it
	// and let go, as the player does. No controller is shown, so none is the keyboard, whose keys are not changed here.
	controller waiting_on(model& m, std::uint32_t row_index, std::uint64_t& now)
	{
		controller c;
		c.show(0);
		c.level = page::controls;
		c.focus_controls(row_index);
		pbd::controllers::publish({});
		check(c.poll(m, cross, now += 10) == effect::none && c.capture.active, "Cross on an action makes its row wait");
		check(c.poll(m, cross, now += 10) == effect::none && c.capture.masked == cross, "the Cross that did it is not its button");
		check(c.poll(m, 0, now += 10) == effect::none && c.capture.masked == 0, "once let go, the next press of it counts");
		return c;
	}

	// A tap of `button` while a row waits: down, then let go.
	effect tap(controller& c, model& m, word button, std::uint64_t& now)
	{
		check(c.poll(m, button, now += 10) == effect::none, "a button acts when it is let go, not before");
		return c.poll(m, 0, now += 10);
	}
} // namespace

PBD_TEST(PbdButtonLayout, TheButtonLayoutShowsEachActionsButtons)
{
	pbd::controllers::publish({});
	auto m = controls_model();
	controller c;
	c.show(0);
	c.focus = at(row::controls);
	check(c.press(m, cross) == effect::none && c.level == page::controls, "Settings reaches the Button Layout without leaving the game");
	check(c.press(m, right) == effect::controls && m.current.input.device == "pad:test", "the connected controller can be changed in game");
	auto v = make_view(m, c, run_kind::practice);
	check(v.controls && v.row_count == controls_count && v.rows[0].value == "Arcade stick", "the controller row names the controller");
	check(v.rows[1].value == "{square}", "the first attack's button");
	check(v.rows[4].value == "{circle}", "the fourth attack's button");
	check(v.rows[5].label == "1+2" && v.rows[5].value == pbd::controllers::settings::no_button && v.rows[15].label == "1+2+3+4",
		"then every combination, a dash for no button");
	m.current.input.mapping[4] = "1";
	check(make_view(m, c, run_kind::practice).rows[1].value == "{square}/{l1}", "an action on two buttons shows both");
	pbd::controllers::display numbers;
	numbers.active = true;
	numbers.family = "numbers";
	pbd::controllers::publish(numbers);
	check(make_view(m, c, run_kind::practice).rows[1].value == "Square, L1", "the 1 / 2 / 3 / 4 icons give way to the buttons' names");
	pbd::controllers::publish({});
	m.current.input.mapping[4] = "off";
}

PBD_TEST(PbdButtonLayout, TheButtonLayoutsFocusRunsDownOneColumnAndWraps)
{
	auto m = controls_model();
	controller c;
	c.show(0);
	c.level = page::controls;
	c.focus_controls(0);
	// Up and Down run down the one column and wrap at its ends: the controller, the fifteen actions, Reset to default and Back.
	// Left and Right change only the controller.
	c.press(m, down);
	check(c.controls_focus == 1, "Down from the controller reaches Left Punch (1)");
	check(c.press(m, right) == effect::none && c.press(m, left) == effect::none, "Left and Right do nothing on an action's row");
	check(c.controls_focus == 1 && m.current.input.device == "keyboard", "neither the focus nor the controller moves");
	for (int i = 0; i < 14; ++i)
		c.press(m, down);
	check(c.controls_focus == 15, "the actions run down one column to 1+2+3+4");
	c.press(m, down);
	check(c.controls_focus == controls_reset, "then Reset to default");
	c.press(m, down);
	check(c.controls_focus == controls_back, "then Back");
	c.press(m, down);
	check(c.controls_focus == 0, "Down from Back wraps to the controller");
	c.press(m, up);
	check(c.controls_focus == controls_back, "and Up from the controller to Back");
}

PBD_TEST(PbdButtonLayout, TheButtonLayoutFitsThePanel)
{
	// One column centred in the list column, its rows touching and the commands under a firmer rule, all of it inside the panel
	// above its bottom edge: nothing scrolls.
	for (std::uint32_t i = 1; i < controls_count; ++i)
	{
		const rect above = controls_rect(i - 1), box = controls_rect(i);
		check(box.x == above.x && box.w == above.w, "one column");
		check(box.y == above.y + above.h + (i == controls_reset ? layout_rule : 0.f), "each row right under the one before");
	}
	const rect head = controls_rect(0), foot = controls_rect(controls_back);
	check(head.x - list_left == list_left + list_width - head.x - head.w && head.w == layout_width, "centred in the list column");
	check(head.y == list_top && foot.y + foot.h <= 610.f, "inside the panel, above its edge");
}

PBD_TEST(PbdButtonLayout, AClickOnTheHeaderChangesTheController)
{
	auto m = controls_model();
	m.current.input.device = "pad:test";
	controller c;
	c.show(0);
	c.level = page::controls;
	const rect head = controls_rect(0);
	// A click on the header's left half steps back through the controllers, on its right half forward, as its chevrons show.
	check(c.pointer(m, head.x + 10.f, head.y + 5.f, true) == effect::controls && c.controls_focus == 0, "a click on the header");
	check(m.current.input.device == "keyboard", "on its left half goes back");
	check(c.pointer(m, head.x + head.w - 10.f, head.y + 5.f, true) == effect::controls && m.current.input.device == "pad:test",
		"on its right half forward");
}

PBD_TEST(PbdButtonLayout, BackLeavesTheButtonLayout)
{
	auto m = controls_model();
	controller c;
	c.show(0);
	c.level = page::controls;
	check(c.back(m) == effect::none && c.level == page::settings, "right-click returns from Controls to Settings");
	c.level = page::controls;
	c.controls_only = true;
	m.online = true;
	check(c.back(m) == effect::close && !c.open, "online Controls return directly to the game");
}

PBD_TEST(PbdButtonLayout, ATappedButtonTakesTheActionAndItsOldButtonTakesTheOther)
{
	auto m = controls_model();
	std::uint64_t now = 0;

	// A tap: the button takes the action; the button that had it takes the tapped button's old job, so no attack is lost.
	auto c = waiting_on(m, 1, now);
	auto v = make_view(m, c, run_kind::practice);
	check(v.capturing &&
			  v.prompts.size() == 1 && v.prompts[0].keys == "{start}",
		"the waiting row and the help line say what to do, and how to stop");
	check(tap(c, m, 0x10, now) == effect::controls && m.current.input.mapping[0] == "2" && m.current.input.mapping[1] == "1" && !c.capture.active,
		"Triangle for Left Punch (1): Square takes 2");
	v = make_view(m, c, run_kind::practice);
	check(!v.capturing,
		"the help line says what moved");
	check(c.poll(m, cross, now += 10) == effect::none && c.capture.active, "the next Cross makes the row wait again: the release never acted");
}

PBD_TEST(PbdButtonLayout, CircleTappedIsAChoiceAndHeldIsACancel)
{
	std::uint64_t now = 0;
	// Circle can be given a job by a tap; held, it cancels, and its release then does nothing in the rows.
	auto m = controls_model();
	auto c = waiting_on(m, 3, now);
	check(tap(c, m, circle, now) == effect::controls && m.current.input.mapping[3] == "3" && m.current.input.mapping[2] == "4",
		"a tap of Circle is a choice like any other");
	m = controls_model();
	c = waiting_on(m, 5, now);
	check(c.poll(m, circle, now += 10) == effect::none && c.capture.active, "Circle held");
	check(c.poll(m, circle, now += hold_cancel_ms - 20) == effect::none && c.capture.active, "not yet a cancel");
	check(c.poll(m, circle, now += 20) == effect::none && !c.capture.active, "held long enough, it cancels");
	check(c.poll(m, 0, now += 10) == effect::none && c.level == page::controls && c.open, "its release does not go back");
	check(m.current.input.mapping == controls_model().current.input.mapping, "nothing changed");
}

PBD_TEST(PbdButtonLayout, ReleasingAtTheHoldThresholdKeepsTheOldButtons)
{
	std::uint64_t now = 0;
	auto m = controls_model();
	const auto before = m.current.input.mapping;
	auto c = waiting_on(m, 3, now);
	check(c.poll(m, circle, now += 10) == effect::none);
	check(c.poll(m, circle, now += hold_cancel_ms - 1) == effect::none && c.capture.active);
	check(c.poll(m, 0, ++now) == effect::none && !c.capture.active);
	check(m.current.input.mapping == before);
}

PBD_TEST(PbdButtonLayout, StartADirectionOrBackStopsTheWait)
{
	std::uint64_t now = 0;
	auto m = controls_model();
	// Start and a direction cancel at once; Esc and a right click (back) cancel without leaving the page.
	for (const word way : {start, up, right})
	{
		auto c = waiting_on(m, 6, now);
		check(c.poll(m, way, now += 10) == effect::none && !c.capture.active && c.level == page::controls, "Start or a direction cancels");
		c.poll(m, 0, now += 10);
	}
	auto c = waiting_on(m, 6, now);
	check(c.back(m) == effect::none && !c.capture.active && c.level == page::controls && c.open, "Esc or a right click stops the wait only");
}

PBD_TEST(PbdButtonLayout, ClosingTheMenuEndsTheWait)
{
	std::uint64_t now = 0;
	auto m = controls_model();
	auto c = waiting_on(m, 5, now);
	c.hide();
	check(!c.capture.active, "a closed menu has no waiting row");
}

PBD_TEST(PbdButtonLayout, OnlyAClickElsewhereStopsTheWait)
{
	std::uint64_t now = 0;
	auto m = controls_model();
	auto c = waiting_on(m, 5, now);
	// The pointer: hovering keeps the waiting row, a click on it does nothing, a click anywhere else stops the wait.
	const auto centre = [](rect r)
	{
		return std::pair{r.x + r.w / 2.f, r.y + r.h / 2.f};
	};
	auto [ox, oy] = centre(controls_rect(10));
	check(c.pointer(m, ox, oy, false) == effect::none && c.controls_focus == 5 && c.capture.active, "hovering another row moves nothing");
	auto [wx, wy] = centre(controls_rect(5));
	check(c.pointer(m, wx, wy, true) == effect::none && c.capture.active, "a click on the waiting row keeps it waiting");
	check(c.pointer(m, ox, oy, true) == effect::none && !c.capture.active && c.controls_focus == 5, "a click elsewhere stops the wait");
	check(c.pointer(m, ox, oy, true) == effect::none && c.capture.active && c.controls_focus == 10, "and a click on a row makes it wait");
	check(c.wheel(m, true) == effect::none && c.controls_focus == 10 && c.capture.active, "the wheel does nothing while a row waits");
}

PBD_TEST(PbdButtonLayout, SelectFreesACombinationButNotAnAttack)
{
	std::uint64_t now = 0;
	auto m = controls_model();
	// Select leaves a combination with no button; for an attack it says the attack needs one and keeps waiting.
	m.current.input.mapping[4] = "3+4";
	auto c = waiting_on(m, 6, now);
	check(c.poll(m, pbd::settings_menu::select, now += 10) == effect::controls && m.current.input.mapping[4] == "off" && !c.capture.active,
		"Select: 3+4 has no button");
	c.poll(m, 0, now += 10);
	c = waiting_on(m, 2, now);
	check(c.poll(m, pbd::settings_menu::select, now += 10) == effect::none && c.capture.active,
		"an attack keeps a button");
	c.poll(m, 0, now += 10);
	check(tap(c, m, 0x01, now) == effect::controls && m.current.input.mapping[6] == "2" && m.current.input.mapping[1] == "off",
		"L2 for Right Punch (2): Triangle is free");
}

PBD_TEST(PbdButtonLayout, TwoButtonsTogetherAreNoChoice)
{
	std::uint64_t now = 0;
	// Two buttons at once are no choice: the row waits until both are let go, then takes the next tap.
	auto m = controls_model();
	auto c = waiting_on(m, 7, now);
	check(c.poll(m, 0x04 | 0x08, now += 10) == effect::none, "two together are refused");
	c.poll(m, 0x08, now += 10);
	check(c.poll(m, 0, now += 10) == effect::none && c.capture.active && m.current.input.mapping[5] == "off", "letting go chooses nothing");
	check(c.poll(m, 0x04, now += 10) == effect::none && c.poll(m, 0x04 | 0x08, now += 10) == effect::none && c.capture.settle,
		"a second button while one is held is refused too");
	c.poll(m, 0, now += 10);
	check(tap(c, m, 0x08, now) == effect::controls && m.current.input.mapping[5] == "1+3", "then a tap counts");
}

PBD_TEST(PbdButtonLayout, AButtonHeldElsewhereDoesNotHoldUpTheWait)
{
	std::uint64_t now = 0;
	// A button held on the other controller when the row started waiting never holds it up: only a fresh press counts.
	auto m = controls_model();
	controller c;
	c.show(0);
	c.level = page::controls;
	c.focus_controls(5);
	check(c.poll(m, cross | 0x01, now += 10) == effect::none && c.capture.active && c.capture.masked == (cross | 0x01), "L2 held elsewhere");
	c.poll(m, 0x01, now += 10);
	check(c.poll(m, 0x01 | 0x08, now += 10) == effect::none && c.capture.button == 0x08, "R1 counts though L2 is still down");
	check(c.poll(m, 0x01, now += 10) == effect::controls && m.current.input.mapping[5] == "1+2", "R1 let go: 1+2's button");
	c = waiting_on(m, 6, now);
	check(c.poll(m, 0x02, now += 10) == effect::none && c.poll(m, 0x02 | 0x04, now += 10) == effect::none && c.capture.settle,
		"two together still wait to be let go");
	check(c.poll(m, 0, now += 10) == effect::none && !c.capture.settle && c.capture.active, "once let go, the row waits again");
}

PBD_TEST(PbdButtonLayout, AnAttackKeepsItsLastButton)
{
	std::uint64_t now = 0;
	// A button that would leave an attack without one is refused; one that already does the action changes nothing.
	auto m = controls_model();
	auto c = waiting_on(m, 5, now);
	check(tap(c, m, 0x80, now) == effect::none && m.current.input.mapping[0] == "1",
		"Square is the only button for Left Punch (1)");
	c = waiting_on(m, 4, now);
	check(tap(c, m, circle, now) == effect::none, "Circle already does 4");
	auto combination = waiting_on(m, 9, now);
	check(tap(combination, m, 0x80, now) == effect::none && m.current.input.mapping[0] == "1", "the same rule for every combination");
}

PBD_TEST(PbdButtonLayout, AButtonGivenAnActionTwiceFreesTheOther)
{
	std::uint64_t now = 0;
	auto m = controls_model();
	// A layout saved before each action had one button can give it two: the pressed one keeps it, the other is freed.
	m.current.input.mapping[5] = "4";
	auto c = waiting_on(m, 4, now);
	check(tap(c, m, circle, now) == effect::controls && m.current.input.mapping[5] == "off" && m.current.input.mapping[3] == "4",
		"Circle keeps 4 and R1 no longer does it");
}

PBD_TEST(PbdButtonLayout, AButtonDoesOneActionAndAnAttackKeepsAButton)
{
	using namespace pbd::controllers::settings;
	using mapping = pbd::controllers::settings::layout;
	mapping layout{"1", "2", "3", "4", "1+2", "off", "1+2", "off", "off", "off"};
	const auto before_invalid = layout;
	check(assign_slot(layout, "1", UINT32_MAX) == assigned::unchanged && layout == before_invalid);
	check(assign_slot(layout, "1+2", 5) == assigned::changed && layout == mapping{"1", "2", "3", "4", "off", "1+2", "off", "off", "off", "off"},
		"a combination moves to the pressed button; a second button that held it is freed");
	check(assign_slot(layout, "1+2", 0) == assigned::changed && layout == mapping{"1+2", "2", "3", "4", "off", "1", "off", "off", "off", "off"},
		"the button it came from takes the pressed button's old job");
	check(assign_slot(layout, "3+4", 1) == assigned::last_attack && layout[1] == "2", "an attack's last button keeps it");
	check(assign_slot(layout, "1", 5) == assigned::unchanged, "a button that does the action already changes nothing");
	layout[9] = "1";
	check(assign_slot(layout, "1", 5) == assigned::changed && layout[5] == "1" && layout[9] == "off",
		"and frees another button that did it too");
	check(assign_slot(layout, "4", 9) == assigned::changed && layout[9] == "4" && layout[3] == "off", "R3 takes an attack");
	check(slot_tokens(layout, "4", false) == "{r3}" && slot_tokens(layout, "4", true) == "R3", "by its glyph, or by name");
	check(is_attack("4") && !is_attack("1+2") && !is_attack("off"), "the attacks are 1 to 4");
	check(limbs("1") == 1u && limbs("2+4") == 0b1010u && limbs("1+2+3+4") == 0b1111u && limbs("off") == 0u,
		"the limbs each action lights");
}

PBD_TEST(PbdButtonLayout, L3AndR3TakeAnActionLikeAnyButton)
{
	std::uint64_t now = 0;
	// L3 and R3 take an action as any button does. R3 with one no longer remembers the position in Practice, which the help
	// line says from the button's side; its own job and Take Control in a replay read the button before the layout.
	auto m = controls_model();
	auto c = waiting_on(m, 5, now);
	auto v3 = make_view(m, c, run_kind::practice);
	check(v3.prompts.size() == 2 && v3.prompts[0].keys == "{select}",
		"a combination's row names Select for no button");
	check(tap(c, m, r3, now) == effect::controls && m.current.input.mapping[9] == "1+2",
		"R3 takes 1+2, and the player is told what it no longer does");
	c = waiting_on(m, 6, now);
	check(tap(c, m, l3, now) == effect::controls && m.current.input.mapping[8] == "3+4", "L3 takes 3+4");
	const auto decoded = pbd::json::json_parser(changes_json(m)).parse();
	check(decoded.value);
	const auto* patch = decoded.value->find("patch");
	check(patch);
	const auto* controls = patch->find("controls");
	check(controls);
	const auto* mapping = controls->find("buttonMapping");
	check(mapping && pbd::json::is(mapping->find("l3"), "3+4") && pbd::json::is(mapping->find("r3"), "1+2"),
		"the stick clicks are saved by name");
	check(make_view(m, c, run_kind::practice).rows[5].value == "{r3}", "R3's row shows its glyph");
}

PBD_TEST(PbdButtonLayout, TheKeyboardsKeysAreNotChangedHere)
{
	std::uint64_t now = 0;
	// The keyboard: its keys are the launcher's to change, so a row never waits for a key here; a key's button would change the
	// layout every controller shares.
	pbd::controllers::display keyboard;
	keyboard.active = true;
	keyboard.family = "keyboard";
	pbd::controllers::publish(keyboard);
	auto m = controls_model();
	controller c;
	c.show(0);
	c.level = page::controls;
	c.focus_controls(10);
	check(c.press(m, cross) == effect::none && !c.capture.active,
		"Enter on an action waits for nothing");
	check(m.current.input.mapping == controls_model().current.input.mapping, "and changes nothing");
	c = waiting_on(m, 5, now);
	pbd::controllers::publish(keyboard);
	check(tap(c, m, 0x08, now) == effect::none && !c.capture.active &&
			  m.current.input.mapping == controls_model().current.input.mapping,
		"a key pressed while a row waits for a controller's button ends the wait and changes nothing");
	pbd::controllers::publish({});
}

PBD_TEST(PbdButtonLayout, WithoutControllerSettingsNoRowWaits)
{
	auto m = controls_model();
	controller c;
	// Without this PC's controller settings (an older input handler) the layout is the launcher's to change.
	m.controllers.clear();
	c.show(0);
	c.level = page::controls;
	c.focus_controls(3);
	check(c.press(m, cross) == effect::none && !c.capture.active,
		"no row waits where the menu cannot change the layout");
}

// Offline publication and menu changes preserve each device's layout; unmapped legacy devices retain the shown layout.
PBD_TEST(PbdButtonLayout, EachDeviceKeepsItsOwnLayout)
{
	namespace input = pbd::controllers::settings;
	struct restore_settings
	{
		input::snapshot current;
		std::vector<input::exchange::change> requested;
		std::uint64_t revision, attacks;
		bool changed;
		restore_settings()
		{
			std::lock_guard lock(input::detail::shared.mutex);
			current = input::detail::shared.current;
			requested = input::detail::shared.requested;
			revision = input::detail::shared.revision;
			attacks = input::attack_masks().load();
			changed = input::mapping_changed().load();
		}
		~restore_settings()
		{
			std::lock_guard lock(input::detail::shared.mutex);
			input::detail::shared.current = std::move(current);
			input::detail::shared.requested = std::move(requested);
			input::detail::shared.revision = revision;
			input::attack_masks().store(attacks);
			input::mapping_changed().store(changed);
		}
	} restore;
	auto m = controls_model();
	input::layouts layouts;
	layouts.first[4] = "1+3";
	layouts.saved["pad:two"] = input::values{}.mapping;
	layouts.saved["pad:two"][0] = "1+2";
	layouts.saved["keyboard"] = input::values{}.mapping;
	layouts.saved["keyboard"][5] = "3+4";
	const auto devices = std::vector<input::device>{{"keyboard", "Keyboard"}, {"pad:test", "Arcade stick"}, {"pad:two", "Pad two"}};
	auto seen = input::current_revision();
	const auto reopen = [&](std::string_view device)
	{
		auto view = layouts.presentation(device, devices, "pad:two");
		input::publish(std::move(view.current), std::move(view.devices), seen);
		const auto published = input::read();
		m.current.input = published.current;
		m.controllers = published.devices;
	};
	reopen("pad:two");
	check(m.current.input.mapping == layouts.saved["pad:two"], "reopening takes the selected pad's effective mapping");
	controller c;
	c.show(0);
	c.level = page::controls;
	c.focus_controls(0);
	check(c.press(m, right) == effect::controls && m.current.input.device == "keyboard" && m.current.input.mapping == layouts.saved["keyboard"],
		"switching to Keyboard restores its own mapping");
	check(input::submit(m.current.input));
	for (const auto& change : input::take(seen))
		layouts.saved[change.device] = change.mapping;
	reopen("keyboard");
	check(m.current.input.mapping[5] == "3+4" && m.current.input.mapping[0] == "1", "Keyboard survives publication and reopen without a pad's macro");
	check(c.press(m, left) == effect::controls && m.current.input.device == "pad:two" && m.current.input.mapping == layouts.saved["pad:two"]);
	m.current.input.mapping[6] = "2+4";
	check(submit_controls(m));
	for (const auto& change : input::take(seen))
		layouts.saved[change.device] = change.mapping;
	reopen("pad:two");
	check(m.current.input.mapping[0] == "1+2" && m.current.input.mapping[6] == "2+4", "editing one action preserves the pad's other macro");
	check(c.press(m, right) == effect::controls && m.current.input.mapping == layouts.saved["keyboard"] && m.current.input.mapping[5] == "3+4",
		"the pad's edit leaves Keyboard's macro intact");
	check(layouts.for_player("unmodified", 0)[4] == "1+3" && layouts.for_player("unmodified", 1)[4] == "off",
		"unedited devices keep the first-player launcher and second-player default layouts");
	m.controllers.push_back({"legacy", "Legacy controller"});
	const auto before_legacy = m.current.input.mapping;
	show_controller(m, "legacy");
	check(m.current.input.mapping == before_legacy, "a genuinely unmapped legacy device retains the shown layout");
	show_controller(m, "pad:two");
	check(m.current.input.device == "pad:two", "Button setup opens on its controller");

	const auto accepted = m.current.input;
	note_changes_sent(m);
	auto expected = m;
	input::publish({}, {devices.front()}, seen);
	m.controllers = input::read().devices;
	c.focus_controls(controls_reset);
	check(c.press(m, cross) == effect::controls && m.current.input != accepted);
	check(!submit_controls(m) && m.current.input == accepted, "unplugging the pad refuses its reset");
	m.current.volume = expected.current.volume = 35;
	check(changes_json(m) == changes_json(expected), "a volume edit saves the last accepted layout");
	note_changes_sent(m);
	c.hide();
	check(changes_json(m) == changes_json(expected), "closing cannot save the refused reset");

	auto only = layouts.presentation("keyboard", {devices.front()}, "keyboard");
	input::publish(only.current, only.devices, seen);
	m.controllers = only.devices;
	m.current.input = only.current;
	c.show(0);
	c.level = page::controls;
	const auto click = [&](unsigned row)
	{
		const auto box = controls_rect(row);
		check(c.pointer(m, box.x + box.w / 2.f, box.y + box.h / 2.f, true) == effect::controls);
		check(submit_controls(m));
	};
	click(controls_reset);
	const auto reset = m.current.input;
	check(reset.mapping[4] == "1+2" && reset != only.current);
	click(0);
	check(m.current.input == reset && input::read().current == reset, "a queued header click undid the keyboard reset");
}

PBD_TEST(PbdButtonLayout, TheLayoutIsSavedByButtonName)
{
	auto m = controls_model();
	m.current.input.device = "pad:test";
	// The changes file keeps the launcher's button-by-button format.
	std::uint64_t now = 0;
	auto c = waiting_on(m, 5, now);
	check(tap(c, m, 0x08, now) == effect::controls && m.current.input.mapping[5] == "1+2", "R1 tapped is 1+2's button");
	const auto decoded = pbd::json::json_parser(changes_json(m)).parse();
	check(decoded.value);
	check(pbd::json::is(decoded.value->find("controllerLastUsed"), "pad:test"));
	const auto* patch = decoded.value->find("patch");
	check(patch);
	const auto* controls = patch->find("controls");
	check(controls);
	const auto* mapping = controls->find("buttonMapping");
	check(mapping && pbd::json::is(mapping->find("r1"), "1+2"), "the layout is saved by button name");
}

// Default: the launcher's layout, with 1+2 on L1 for the keyboard.
PBD_TEST(PbdButtonLayout, ResetGivesTheDevicesOwnDefault)
{
	auto m = controls_model();
	m.current.input.mapping = {"2", "1", "3", "4", "off", "1+2", "off", "off", "off", "1+3"};
	controller c;
	c.show(0);
	c.level = page::controls;
	c.focus_controls(controls_reset);
	check(c.press(m, cross) == effect::controls &&
			  m.current.input.mapping == pbd::controllers::settings::layout{"1", "2", "3", "4", "1+2", "off", "off", "off", "off", "off"},
		"Reset to default, with O's 1+2 for the keyboard");
	check(c.press(m, cross) == effect::none, "a second reset changes nothing");
	m.current.input.device = "pad:test";
	check(c.press(m, cross) == effect::controls && m.current.input.mapping[4] == "off", "a pad's default has L1 free");
}
