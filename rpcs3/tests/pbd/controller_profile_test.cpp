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
	raw.buttons.resize(2);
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
