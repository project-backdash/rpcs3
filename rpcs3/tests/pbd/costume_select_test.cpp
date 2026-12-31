#include "pbd_test.h"
#include "custom_catalogue_fixture.h"
#include "select_tables_fixture.h"
#include "Emu/PBD/core/match/pbd_select_timer.h"
#include "Emu/PBD/emulator/customs/pbd_costume_select.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"

PBD_TEST(PbdCostumePanel, OfflineMenusCreateTheirControlLayerWithoutAnOnlineSet)
{
	using pbd::costume_panel::requested;
	for (unsigned modes = 0; modes < 16; ++modes)
		pbd::test::check(requested(modes & 1, modes & 2, modes & 4, modes & 8) == (modes != 0));
}

using pbd::test::check;
using namespace pbd::costume_select;

PBD_TEST(PbdCostumePanel, UsesStockNamesAndPublishesOnlyChangedViews)
{
	const pbd::test::custom_catalogue_scope fixture;
	using namespace pbd::costume_panel;
	using pbd::custom_files::fighter_of;
	check(fighter_of(77).name == "Armor King" && fighter_of(78).name == "Armor King");
	// The launcher files Panda's costume apart from Kuma's.
	check(fighter_of(11).name == "Kuma" && fighter_of(11).id == "kuma" && fighter_of(31).name == "Panda" && fighter_of(31).id == "panda");
	for (u32 selected = 0; selected < 84; ++selected)
		check(!fighter_of(selected).name.empty() && !fighter_of(selected).id.empty());
	constexpr u32 past_the_catalogue = pbd::custom_catalogue::row_count;
	check(fighter_of(past_the_catalogue).id.empty() && fighter_of(past_the_catalogue).name.empty());
	check(label(card{pbd::custom_look::look{77}, 0, {}}) == "DEFAULT 01");
	check(label(card{pbd::custom_look::look{78}, 0, 9}) == "CUSTOM 10");
	publish({42, true, true, 0, 0, {{pbd::custom_look::look{77}, 0x80, {}}}});
	const auto first = load();
	const auto serial = revision();
	publish(first);
	check(revision() == serial);
	publish({43});
	check(revision() == serial + 1 && !load().visible && load().generation == 43);
}

namespace
{
	pbd::hidden_selection::observation selecting(u32 fighter = 31)
	{
		pbd::hidden_selection::observation out;
		out.verified = true;
		out.mode = 10;
		out.scene = 3;
		out.subscene = 44;
		out.grid_mode = 1;
		out.state = 3;
		out.base_character = fighter;
		return out;
	}
} // namespace

PBD_TEST(PbdCostumeSelect, EveryStockCostumeHasItsOwnConfirm)
{
	const auto tables = pbd::test::select_tables();
	u32 total = 0;
	for (u32 fighter = 0; fighter < 35; ++fighter)
	{
		const auto list = cards(tables, fighter);
		check(list.size() == tables.costumes[fighter].rows.size());
		for (u32 i = 0; i < list.size(); ++i)
		{
			check(list[i].look.row == tables.costumes[fighter].rows[i] && !list[i].slot);
			check(list[i].confirm == pbd::hidden_selection::resolve(tables, list[i].look.row)->confirm);
			++total;
		}
	}
	check(total == 84 && cards(tables, 7).size() == 5 && cards(tables, 24).size() == 4);
	auto unavailable = tables;
	unavailable.verified = false;
	check(cards(unavailable, 31).empty() && cards(tables, 35).empty());
	unavailable = tables;
	unavailable.ban_jinpachi = true;
	check(cards(unavailable, 34).empty());
}

PBD_TEST(PbdCostumeSelect, OnePhysicalConfirmCannotChooseBothPracticeFighters)
{
	const auto tables = pbd::test::select_tables();
	row player, dummy;
	confirm_release shared;
	const auto seen = selecting();
	const auto picked = player.step(tables, seen, cross);
	check(picked.picked.has_value());
	shared.consume();
	for (u32 poll = 0; poll < 120; ++poll)
		check(shared.holds(cross));
	check(shared.holds(0));
	check(!shared.holds(left));
	check(dummy.step(tables, seen, left).word == left);
	check(!shared.holds(cross));
	check(dummy.step(tables, seen, cross).picked.has_value());
	shared.consume();
	check(shared.holds(cross) && shared.holds(0) && !shared.holds(right));
}

PBD_TEST(PbdCostumeSelect, CrossAlwaysPicksDefaultOneAndSquareRemembersTheLastPick)
{
	const auto tables = pbd::test::select_tables();
	const auto seen = selecting(7);
	row menu;
	check(menu.step(tables, seen, square).word == 0 && menu.open());
	for (u32 i = 0; i < 4; ++i)
	{
		menu.step(tables, seen, 0);
		menu.step(tables, seen, right);
	}
	menu.step(tables, seen, 0);
	const auto fifth = menu.step(tables, seen, cross);
	check(fifth.picked && fifth.picked->look.row == 20 && fifth.word == circle && !menu.open());
	check(menu.step(tables, seen, cross).word == 0);
	menu.step(tables, seen, 0);
	menu.step(tables, seen, square);
	check(menu.open() && menu.focus() == 4);
	menu.step(tables, seen, 0);
	menu.step(tables, seen, circle);
	check(!menu.open());
	menu.step(tables, seen, 0);
	const auto plain = menu.step(tables, seen, cross);
	check(plain.picked && plain.picked->look.row == 16 && plain.word == square);
}

PBD_TEST(PbdCostumeSelect, ThePanelHoldsEveryButtonAndLeavesTheRosterCursorAlone)
{
	const auto tables = pbd::test::select_tables();
	const auto seen = selecting();
	row menu;
	check(menu.step(tables, seen, left | l1 | r1 | start | circle).word == left);
	menu.step(tables, seen, 0);
	const auto setup = menu.step(tables, seen, triangle);
	check(setup.controller_setup && setup.word == 0);
	menu.step(tables, seen, 0);
	menu.step(tables, seen, square);
	check(menu.step(tables, seen, square).word == 0 && menu.focus() == 0);
	menu.step(tables, seen, left);
	check(menu.focus() == 1);
	check(menu.step(tables, seen, left).word == 0 && menu.focus() == 1);
	menu.step(tables, seen, circle);
	check(!menu.open() && menu.step(tables, seen, circle | cross).word == 0);
	menu.step(tables, seen, 0);
	check(menu.step(tables, seen, right).word == right);
}

PBD_TEST(PbdCostumeSelect, OtherModesAndUnverifiedScreensKeepTheirInput)
{
	const auto tables = pbd::test::select_tables();
	for (u32 mode : {0u, 5u, 12u})
	{
		row menu;
		auto seen = selecting();
		seen.mode = mode;
		check(!menu.step(tables, seen, square).word && !menu.open());
	}
	row menu;
	auto seen = selecting();
	menu.step(tables, seen, square);
	seen.scene = 17;
	check(!menu.step(tables, seen, cross).word && !menu.open());
	seen = selecting();
	seen.verified = false;
	check(!menu.step(tables, seen, square).word);
}

PBD_TEST(PbdCostumeSelect, OnlyCharacterSamplesReadTablesAndSlots)
{
	const auto tables = pbd::test::select_tables();
	auto seen = selecting();
	seen.mode = 4;
	row menu;
	u32 reads = 0, slots = 0;
	const auto sample = [&](u16 word)
	{
		return menu.sample(seen, word, false, [&]
			{
				++reads;
				return &tables;
			},
			[&]
			{
				++slots;
				return std::span<const std::optional<pbd::custom_look::look>>{};
			});
	};
	check(sample(square).word == 0 && menu.open());
	seen.state = 12;
	check(!sample(0).word && !menu.open() && menu.choices().empty());
	seen.state = pbd::select_timer::state_stage;
	for (u32 i = 0; i < 300; ++i)
		check(!sample(square).word);
	check(reads == 1 && slots == 1 && !pbd::costume_panel::compose(1, 0, menu).visible);
	seen.state = pbd::select_timer::state_character;
	check(sample(square).word == 0 && !menu.open() && reads == 2 && slots == 2);
	sample(0);
	check(sample(square).word == 0 && menu.open());
}

PBD_TEST(PbdCostumeSelect, OneVerifiedCursorPerSideAndSample)
{
	unsigned reads = 0;
	const auto read = [&](u32 role) -> std::optional<pbd::hidden_selection::observation>
	{
		if (++reads == 1)
			return {};
		return selecting(7 + role);
	};
	pbd::hidden_selection::selection_pass pass;
	check(!pass.get(0, read));
	const auto* timer = pass.get(0, read);
	check(timer && timer->base_character == 7 && pass.get(0, read) == timer && reads == 2);
	const auto* other = pass.get(1, read);
	check(other && other->base_character == 8 && reads == 3);
	pbd::hidden_selection::selection_pass next;
	check(next.get(0, read) && reads == 4);
}

PBD_TEST(PbdCostumeSelect, AnIdleClosedRowKeepsOnlyItsHintUntilAnActionOrDeadline)
{
	const auto tables = pbd::test::select_tables();
	for (const bool expired : {true, false})
	{
		row menu;
		auto seen = selecting(7);
		u32 reads = 0, slots = 0;
		const auto sample = [&](u16 word, bool deadline = false)
		{
			return menu.sample(seen, word, deadline, [&]
				{
					++reads;
					return &tables;
				},
				[&]
				{
					++slots;
					return std::span<const std::optional<pbd::custom_look::look>>{};
				});
		};
		check(sample(0).word == u16{0});
		const auto hint = pbd::costume_panel::compose(1, 0, menu);
		check(hint.visible && !menu.open());
		for (u32 i = 0; i < 300; ++i)
			check(sample(0).word == u16{0});
		check(reads == 1 && slots == 1 && hint == pbd::costume_panel::compose(1, 0, menu));
		seen.base_character = 8;
		check(sample(0).word == u16{0} && reads == 2);
		seen.state = pbd::select_timer::state_stage;
		check(!sample(0).word && menu.choices().empty());
		seen = selecting(7);
		check(sample(0).word == u16{0} && reads == 3);
		check(sample(triangle).controller_setup && reads == 4);
		check(sample(0).word == u16{0} && reads == 4);
		const auto choice = sample(expired ? u16{0} : cross, expired);
		check(reads == 5 && slots == 5 && choice.picked && choice.picked->look.row == 16 && choice.word == square);
	}
}

PBD_TEST(PbdCostumeSelect, AnOpenRowKeepsItsButtonsAndCardsWithoutAnotherTableRead)
{
	const auto tables = pbd::test::select_tables();
	auto seen = selecting(7);
	seen.mode = 4;
	row menu;
	pbd::select_timer::timer timer;
	check(timer.begin(30, 15, 0));
	pbd::select_timer::view grid{true, true, pbd::supported_game::scene::character_select, {3, 3}};
	u32 reads = 0, slots = 0, source = 0;
	const auto sample = [&](u16 word)
	{
		const auto choice = menu.sample(seen, word, false, [&]
			{
				return ++reads == 1 ? &tables : nullptr;
			},
			[&]
			{
				++slots;
				return std::span<const std::optional<pbd::custom_look::look>>{};
			});
		return timer.sample(source++, grid, choice.word.value_or(word));
	};
	check(sample(square) == 0 && menu.open());
	check(sample(0) == 0 && sample(right) == 0 && menu.focus() == 1);
	check(reads == 1 && slots == 1);
	seen.base_character = 8;
	check(sample(cross) == 0 && reads == 2 && slots == 1);
}

PBD_TEST(PbdCostumeSelect, VersusCountdownChoosesTheHighlightOrDefaultOne)
{
	const auto tables = pbd::test::select_tables();
	auto seen = selecting(7);
	seen.mode = 4;
	row menu;
	check(menu.step(tables, seen, square).word == 0 && menu.open());
	menu.step(tables, seen, right);
	check(menu.focus() == 1);
	const auto expired = menu.step(tables, seen, right, {}, true);
	check(expired.picked && expired.picked->look.row == 17 && !menu.open());
	for (u32 frame = 0; frame < 24; ++frame)
		check(menu.step(tables, seen, 0, {}, true).picked == expired.picked);
	menu.step(tables, seen, 0);
	menu.step(tables, seen, square);
	menu.step(tables, seen, circle);
	const auto closed = menu.step(tables, seen, circle, {}, true);
	check(closed.picked && closed.picked->look.row == 16);
}

PBD_TEST(PbdCostumeSelect, DoubleTapKeepsTheSlotOfTheQueuedConfirmation)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto tables = pbd::test::select_tables();
	auto seen = selecting();
	seen.mode = 4;
	std::array<std::optional<pbd::custom_look::look>, custom_slots> slots{};
	slots[2] = pbd::custom_look::look{78, {106, 107, 108, 109}};
	pbd::custom_wire::pick pick;
	pick.table.resize(pbd::custom_wire::block_bytes, 255);
	const auto bytes = pbd::custom_wire::pack(*slots[2]);
	std::copy(bytes.begin(), bytes.end(), pick.table.begin() + 2 * bytes.size());

	row menu;
	pbd::select_timer::timer timer;
	check(timer.begin(30, 15, 0));
	const pbd::select_timer::view grid{true, true, seen.scene, {seen.state, seen.state}};
	u32 source = 0;
	const auto sample = [&](u16 raw)
	{
		const auto action = menu.step(tables, seen, raw, slots);
		const auto word = timer.sample(source++, grid, action.word.value_or(raw), 6);
		if (action.picked && word)
			pick.slot = action.picked->slot ? *action.picked->slot + 1 : 0;
		return word;
	};
	check(!sample(square) && !sample(r1));
	check(sample(cross) == pbd::hidden_selection::resolve(tables, 78)->confirm);
	check(!sample(0));
	const auto second = sample(cross);
	const auto drawn = pbd::custom_wire::resolve(pick, 78);
	check(drawn && drawn->value == bytes && !second);
	// If the game stayed on the grid, a later fresh press can choose the default.
	for (u32 i = 0; i < pbd::select_timer::confirm_flight_samples; ++i)
		check(!sample(0));
	check(sample(cross) == pbd::hidden_selection::resolve(tables, 77)->confirm && !pick.slot);
}

PBD_TEST(PbdCostumeSelect, CustomsAreBoundedValidatedAndGroupedAfterDefaults)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto tables = pbd::test::select_tables();
	std::array<std::optional<pbd::custom_look::look>, 21> slots;
	slots[0] = pbd::custom_look::look{77, {101, 102, 103, 104}};
	slots[2] = pbd::custom_look::look{78, {106, 107, 108, 109}};
	slots[3] = pbd::custom_look::look{0};
	slots[4] = pbd::custom_look::look{77, {101, 111, 103, 104}};
	slots[20] = slots[0];
	auto list = cards(tables, 31, slots);
	check(list.size() == 4 && list[2].slot == 0 && list[3].slot == 2);
	// The second ten: another costume's look in a slot that is taken (Kuma and Panda) has the same number and its own confirm.
	slots[10] = slots[2];
	list = cards(tables, 31, slots);
	check(list.size() == 5 && list[4].slot == 0 && list[4].look.row == 78 && list[4].confirm != list[2].confirm);
	slots[10].reset();
	row menu;
	const auto seen = selecting();
	menu.step(tables, seen, square, slots);
	menu.step(tables, seen, r1, slots);
	check(menu.focus() == 2);
	menu.step(tables, seen, l1, slots);
	check(menu.focus() == 0);
	menu.step(tables, seen, r1, slots);
	const auto chosen = menu.step(tables, seen, cross, slots);
	check(chosen.picked && chosen.picked->slot == 0 && chosen.word == square);
	menu.step(tables, seen, 0, slots);
	slots[0].reset();
	menu.step(tables, seen, square, slots);
	check(menu.focus() == 0);
}

PBD_TEST(PbdCostumePanel, BothOnlineSidesPublishTheirOwnOpenPickerAndSavedChoice)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto tables = pbd::test::select_tables();
	std::array<std::optional<pbd::custom_look::look>, 10> slots;
	slots[2] = pbd::custom_look::look{77, {101, 102, 103, 104}};
	for (u32 side : {0u, 1u})
	{
		auto seen = selecting();
		seen.mode = 4;
		seen.pad_role = side;
		row menu;
		check(menu.step(tables, seen, square, slots).word == 0);
		const auto opened = pbd::costume_panel::compose(100 + side, side, menu);
		check(opened.visible && opened.open && opened.side == side && opened.cards.size() == 3);
		pbd::costume_panel::publish(opened);
		check(pbd::costume_panel::load() == opened);
		menu.step(tables, seen, 0, slots);
		menu.step(tables, seen, r1, slots);
		const auto highlighted = pbd::costume_panel::compose(100 + side, side, menu);
		check(highlighted.visible && highlighted.open && highlighted.cards[highlighted.focus].slot == 2);
		menu.step(tables, seen, 0, slots);
		const auto picked = menu.step(tables, seen, cross, slots);
		check(picked.picked && picked.picked->slot == 2 && !menu.open());
	}
}
