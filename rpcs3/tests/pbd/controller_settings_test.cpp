#include "pbd_test.h"

#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/core/practice/pbd_practice_button_map.h"

#include <array>
#include <cstdint>
#include <mutex>

using namespace pbd::controllers::settings;
using pbd::test::check;
namespace practice = pbd::practice::controls;

namespace
{
	// The settings of the process, which the menu, the controllers and the fight share: a test starts from unset ones and
	// leaves them so.
	struct shared_settings
	{
		shared_settings()
		{
			clear();
		}
		~shared_settings()
		{
			clear();
		}
		static void clear()
		{
			auto& shared = pbd::controllers::settings::detail::shared;
			std::lock_guard lock(shared.mutex);
			shared.current = {};
			shared.requested = {};
			shared.revision = 0;
			shared.menu_word.store(0);
			shared.dpad_word.store(0);
			shared.active.store(false);
			mapping_changed().store(false);
			attack_masks().store(0);
		}
	};
} // namespace

PBD_TEST(PbdControllerSettings, AHeldSecondButtonStaysDownThroughoutTheNextPoll)
{
	const shared_settings scope;
	menu_sample sample;
	sample.first = 0;
	sample.second = 8;
	sample.publish();
	sample.first = 1;
	check(menu_word().load() == 8);
	sample.second = 8;
	sample.publish();
	check(menu_word().load() == 9);
	sample.publish();
	check(menu_word().load() == 1);
}

PBD_TEST(PbdControllerSettings, AFightReadsAMappingAsSoonAsItIsChosen)
{
	shared_settings board;
	values live;
	live.device = "keyboard";
	live.mapping[4] = "1+2+3";
	publish(live, {{"keyboard", "Keyboard"}});
	check(remap_attacks(0x1004) == 0x10d0, "Take Control starts with the saved macro and keeps its direction");
	const std::array<std::uint16_t, 5> masks{208, 176, 224, 112, 240};
	for (unsigned i = 0; i < masks.size(); ++i)
	{
		live.mapping[4] = assignments[11 + i];
		check(submit(live), "a live macro change is accepted for a connected controller");
		check(remap_attacks(0x8004) == (0x8000 | masks[i]), "Take Control uses every attack in the new macro");
		check(practice::map_attacks(0x8004, practice::defaults) == (0x8000 | masks[i]),
			"Practice and Take Control use the same live mapping");
	}
}

PBD_TEST(PbdControllerSettings, AnOlderSnapshotCannotUndoAMappingChange)
{
	shared_settings board;
	values live;
	live.device = "keyboard";
	publish(live, {{"keyboard", "Keyboard"}});
	live.mapping[4] = "1+2+3+4";
	check(submit(live), "a live macro change is accepted for a connected controller");
	publish(values{}, {{"keyboard", "Keyboard"}});
	check(remap_attacks(0x0004) == 0x00f0, "an older backend snapshot cannot undo a live mapping change");
	check(read().current.mapping[4] == "1+2+3+4", "reopening Controls retains the submitted value before its next poll");
	live.mapping[4] = "1+4";
	const auto reopened = current_revision();
	publish(live, {{"keyboard", "Keyboard"}}, reopened);
	check(remap_attacks(0x0004) == 0x00a0, "a new backend or a saved-file change takes the current launcher mapping");
}

PBD_TEST(PbdControllerSettings, AStickClickWithAnActionReadsAsItsAttacks)
{
	shared_settings board;
	values live;
	live.device = "keyboard";
	publish(live, {{"keyboard", "Keyboard"}});
	// The stick clicks: with no action a click stays the click (Take Control, Remember); with one, a fight reads that action's
	// attacks in its place.
	live.mapping[9] = "1+2";
	check(submit(live), "R3 can be given an action");
	check(remap_attacks(0x0400 | 0x1000) == (0x1000 | 0x0090) && remap_attacks(0x0200) == 0x0200,
		"a taken fighter's R3 is 1+2 and its L3 the click");
	check(clicks_with_actions() == 0x0400, "only R3 has an action");
	check(practice::map_attacks(0x0400 | 0x0080, practice::defaults) == 0x0090,
		"Practice's fight reads R3 as 1+2 too");
	check(!practice::r3_remembers(practice::defaults), "so R3 no longer remembers the position");
	check(practice::l3_loads(practice::defaults), "L3 with no action loads the remembered position");
	live.mapping[9] = "off";
	live.mapping[8] = "4";
	check(submit(live) && practice::r3_remembers(practice::defaults) &&
			  remap_attacks(0x0400) == 0x0400 && remap_attacks(0x0200 | 0x0020) == 0x0020,
		"R3 off is Remember again; L3 with 4 is a second Right Kick");
	check(!practice::l3_loads(practice::defaults), "L3's live attack mapping owns the click");
	live.mapping[8] = "off";
	check(submit(live) && practice::l3_loads(practice::defaults),
		"Removing L3's action restores Load immediately");
}

PBD_TEST(PbdControllerSettings, EachControllersLatestMappingIsTakenOnce)
{
	shared_settings board;
	values saved;
	saved.device = "pad-a";
	auto seen = current_revision();
	publish(saved, {{"pad-a", "First pad"}, {"pad-b", "Second pad"}}, seen);
	values first, second;
	first.device = "pad-a";
	first.mapping[0] = "1+2";
	second.device = "pad-b";
	second.mapping[1] = "3+4";
	check(submit(first) && submit(second), "both offline controllers can change before the backend polls");
	first.mapping[0] = "1+4";
	check(submit(first), "a pending layout can change again before the backend polls");
	const auto changes = take(seen);
	check(changes.size() == 2 && changes[0] == second && changes[1] == first,
		"the backend takes each device's latest mapping, with the last submitted device last");
	check(seen == current_revision() && take(seen).empty(), "one poll acknowledges the whole batch");
	check(submit(second), "another layout can be pending when a backend opens");
	seen = current_revision();
	check(submit(first), "a new change can arrive before the new backend's first poll");
	const auto fresh = take(seen);
	check(fresh.size() == 1 && fresh[0] == first, "a new backend ignores changes older than its starting revision");
}

PBD_TEST(PbdControllerSettings, ReopeningSetupShowsTheChangeJustMade)
{
	shared_settings board;
	layouts mappings;
	const auto list = [&]
	{
		return mappings.presentation("pad", {{"pad", "Pad"}, {"other", "Other"}}, "pad");
	};
	auto page = list();
	auto seen = current_revision();
	publish(page.current, page.devices, seen);
	values edit{"pad", seated_layout("pad", 0)};
	edit.mapping[4] = "1+2";
	check(submit(edit) && seated_layout("pad", 0) == edit.mapping && seated_layout("pad", 1) == edit.mapping);
	check(seated_layout("other", 1) == values{}.mapping, "the other controller keeps its own layout");
	publish(page.current, page.devices, seen);
	check(seated_layout("pad", 0) == edit.mapping, "a list made before the change cannot hide it");
	for (const auto& taken : take(seen))
		mappings.saved[taken.device] = taken.mapping;
	page = list();
	publish(page.current, page.devices, seen);
	check(seated_layout("pad", 0) == edit.mapping);
}

PBD_TEST(PbdControllerSettings, JoiningPublishesTheNewShoulderBeforeTheNextPeriodicUpdate)
{
	shared_settings clean;
	layouts mappings;
	mappings.first[4] = "1+2";
	check(!publish_due(false, 1001, 1000));
	for (bool joined : {false, true})
	{
		if (publish_due(joined, 250000 + joined, joined ? 250000 : 0))
		{
			auto page = mappings.presentation("pad", {{"pad", "Pad"}}, joined ? "pad" : "");
			publish(std::move(page.current), std::move(page.devices), current_revision());
		}
		const auto snapshot = read();
		check(snapshot.devices.size() == 1 && snapshot.devices.front().mapping[4] == (joined ? "1+2" : "off"));
	}
}
