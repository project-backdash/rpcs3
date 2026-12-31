#include "pbd_test.h"

#include "Emu/PBD/platform/input/pbd_controller_profile.h"

using namespace pbd::controllers;
using pbd::test::check;

PBD_TEST(PbdControllerProfile, OnlyASettingsChangeOrANewPadReadsTheBindings)
{
	using pbd::practice::controls::touchpad_mode;
	layout defaults{};
	defaults[cross] = binding{binding::button, 0};
	defaults[touchpad] = binding{binding::button, 1};
	pad_preferences preferences;
	preferences.family = "xbox";
	preferences.taught[square] = defaults[cross];
	preferences.clip = pbd::clips::parse_pad_button("home");
	unsigned reads = 0;
	const auto read = [&]
	{
		++reads;
		return preferences;
	};

	controller_profile first, second;
	raw_state raw;
	raw.buttons = std::vector<bool>(2);
	for (unsigned i = 0; i < 32; ++i)
	{
		first.refresh(-1, defaults, read);
		second.refresh(-1, defaults, read);
		raw.buttons[0] = i % 2 != 0;
		const auto sample = map({}, raw, first.saved.taught);
		check(sample.buttons == (raw.buttons[0] ? bit(square) : 0u));
	}
	check(first.prompts[square] == "cross" && first.prompts[cross] == "key:Unbound");
	check(first.prompts[pbd::controllers::select] == "touchpad");
	check(first.saved.clip.source == pbd::clips::pad_source::home);
	const auto initial_reads = reads;

	preferences = {};
	preferences.family = "playstation";
	preferences.touch = touchpad_mode::start;
	first.refresh(42, defaults, read);
	first.refresh(42, defaults, read);
	check(!first.saved.taught[square] && first.prompts[cross].empty());
	check(first.prompts[start] == "touchpad" && first.prompts[pbd::controllers::select] == "key:Unbound");
	check(first.saved.clip.source == pbd::clips::pad_source::capture);
	check(first.saved.family == "playstation" && second.saved.family == "xbox");

	// A replacement can connect while the settings file still has the same timestamp.
	controller_profile replacement;
	replacement.refresh(42, defaults, read);
	check(replacement.prompts == first.prompts);
	check(initial_reads == 2 && reads == 4, "unchanged controller settings were read again during polling");
}

PBD_TEST(PbdControllerProfile, EachTaughtHalfOfAnAxisMovesItsOwnDirection)
{
	layout keys{};
	keys[up] = binding{binding::axis, 3, -1};
	keys[square] = binding{binding::axis, 3, 1};
	raw_state raw;
	raw.axes = {0.f, 0.f, 0.f, 1.f};
	auto value = map({}, raw, keys);
	taught_sticks(value, raw, keys, true);
	fold_left_stick(value);
	check(value.buttons == bit(square));
	keys[down] = binding{binding::axis, 1, 1};
	for (const bool practice : {true, false})
	{
		raw.axes[3] = -.75f;
		raw.axes[1] = 0.f;
		value.sticks[1] = 1.f;
		taught_sticks(value, raw, keys, practice);
		check(value.sticks[1] == -.75f);
		raw.axes[3] = 0.f;
		raw.axes[1] = .5f;
		value.sticks[1] = -1.f;
		taught_sticks(value, raw, keys, practice);
		check(value.sticks[1] == .5f);
	}
	keys[down] = binding{binding::axis, 3, 1};
	for (float y : {-.75f, 0.f, .75f})
	{
		raw.axes[3] = y;
		for (const bool practice : {true, false})
		{
			value.sticks[1] = 1.f;
			taught_sticks(value, raw, keys, practice);
			check(value.sticks[1] == y);
		}
	}
}

PBD_TEST(PbdControllerProfile, ASharedTouchpadButtonHasOnlyItsChosenAction)
{
	using namespace pbd::practice::controls;
	constexpr auto back = pbd::controllers::select;
	layout defaults{};
	defaults[back] = defaults[touchpad] = binding{binding::button, 13};
	controller_profile pad;
	pad_preferences settings;
	settings.touch = touchpad_mode::start;
	pad.refresh(1, defaults, [&] { return settings; });
	state report;
	report.buttons = bit(back) | bit(touchpad);
	pad.remove_shared_click(defaults, report);
	touchpad_click click{settings.touch};
	check(!(report.buttons & bit(back)) && click.update(report.buttons & bit(touchpad), {}, true) == pbd::pad_bits::start);
	check(pad.prompts[back] == "key:Unbound" && pad.prompts[start] == "touchpad");
	settings.touch = touchpad_mode::select;
	pad.refresh(2, defaults, [&] { return settings; });
	check(pad.prompts[back].empty());
	settings.taught[back] = binding{binding::button, 3};
	settings.touch = touchpad_mode::start;
	pad.refresh(3, defaults, [&] { return settings; });
	report.buttons |= bit(back);
	pad.remove_shared_click(defaults, report);
	check((report.buttons & bit(back)) && pad.prompts[back] != "key:Unbound");
}

PBD_TEST(PbdControllerProfile, ASharedRightPunchCannotRememberAPracticePosition)
{
	layout defaults{}, taught{};
	defaults[triangle] = defaults[r3] = binding{binding::button, 0};
	const auto word = [&]
	{
		state report;
		report.buttons = bit(triangle) | bit(r3);
		practice_stick_click(report, defaults, taught);
		return report.buttons;
	};
	check(word() == bit(triangle));
	taught[r3] = binding{binding::button, 10};
	check(word() == (bit(triangle) | bit(r3)));
	taught = {};
	defaults[r3] = binding{binding::button, 10};
	check(word() == (bit(triangle) | bit(r3)));
}
