#include "pbd_test.h"
#include "release_on_exit.h"

#include "Emu/PBD/core/display/pbd_control_bar.h"
#include "Emu/PBD/core/practice/pbd_practice_display_model.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_model.h"
#include "Emu/PBD/core/practice/pbd_practice_indicators.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <latch>
#include <optional>
#include <thread>
#include <vector>

using pbd::test::check;

PBD_TEST(PbdPracticeDisplay, EveryDisplayIsShownByDefault)
{
	using namespace pbd::practice;
	// Display defaults: both histories, Attack Info, Frame Data and the control hints are shown.
	const snapshot fresh{};
	check(fresh.displays == display_settings{true, true, true, true, true, true, true}, "Display Settings must default to Display for every row");
	check(!fresh.confirm.open && fresh.confirm.focus == answer_no && fresh.list_legend.count == 0,
		"a fresh view has no question and no legend");
	check(shown_displays(fresh) == fight_displays{{true, true}, true, true, true, true}, "a fresh view shows every display");
}

PBD_TEST(PbdPracticeDisplay, HidingTheOverlayKeepsEachDisplaysChoice)
{
	using namespace pbd::practice;
	// Training Overlay: Display shows each display as its own row says; Hide shows none and keeps every row's choice.
	snapshot view{};
	view.displays.p2_history = false;
	view.displays.frame_data = false;
	view.displays.movement_streaks = false;
	const auto rows = view.displays;
	const fight_displays chosen{{true, false}, true, false, true, false};
	check(shown_displays(view) == chosen, "with the overlay shown, each display follows its own row");
	view.displays.training_overlay = false;
	check(shown_displays(view) == fight_displays{}, "Hide turns off both histories, both panels, the control bar and the streak pop-up");
	view.displays.training_overlay = true;
	check(view.displays == rows, "Hide leaves each display's own choice as it was");
	check(shown_displays(view) == chosen, "Display brings back exactly the displays chosen before");
}

PBD_TEST(PbdPracticeDisplay, AReaderGetsItsOwnCopyOfTheView)
{
	pbd::practice::snapshot original;
	original.active = true;
	original.toast = "Situation saved";
	original.fighters[0].damage = 12;
	pbd::practice::publish(original);
	original.toast.clear();
	original.fighters[0].damage = 99;
	auto loaded = pbd::practice::load();
	check(loaded.toast == "Situation saved" && loaded.fighters[0].damage == 12u, "publisher must copy caller-owned data");
	loaded.toast.clear();
	check(pbd::practice::load().toast == "Situation saved", "loaded view must not mutate shared data");
	check(!pbd::practice::open_menu().open, "a fight without its menu");
	original.native_menu = true;
	original.menu_generation = 7;
	pbd::practice::publish(original);
	check(pbd::practice::open_menu().open && pbd::practice::open_menu().generation == 7, "the open menu and which one it is");
	pbd::practice::publish({});
}

PBD_TEST(PbdPracticeDisplay, AnUnreadValueIsADash)
{
	pbd::practice::feedback hurt;
	hurt.damage = 12;
	// Attack Info and Frame Data: only established values; every other line reads "---".
	const auto attack = pbd::practice::attack_info_text(hurt);
	check(attack[0].value == "---" && attack[1].value == "---" &&
			  attack[2].value == "---" && attack[3].value == "12" &&
			  attack[4].value == "---" && attack[5].value == "---",
		"verified damage must not fabricate the unread Attack Info lines");
	const auto frames = pbd::practice::frame_data_text(hurt);
	check(frames[0].value == "---" && frames[1].value == "---",
		"Absent frame observations leave both lines unavailable");
	const auto coloured = [](const auto& lines)
	{
		return std::count_if(lines.begin(), lines.end(), [](const auto& line)
			{
				return line.advantage;
			});
	};
	check(frames[1].advantage && coloured(frames) == 1 && coloured(attack) == 0, "only the frame advantage takes the colour of its tone");
	pbd::practice::feedback verified;
	verified.damage = 0;
	verified.total_damage = 0;
	verified.hits = 0;
	verified.combo_damage = 35;
	verified.startup = 10;
	verified.on_block = -7;
	verified.outcome = pbd::practice::contact::block;
	const auto zero = pbd::practice::attack_info_text(verified);
	check(zero[0].value == "0" && zero[1].value == "35" && zero[3].value == "0" && zero[4].value == "0" &&
			  pbd::practice::frame_data_text(verified)[1].value == "-7",
		"a verified zero and a signed advantage must be distinct from ---");
	check(zero[2].value == "---", "Hit Properties stays --- until a contact's level is read");
	verified.hit_level = pbd::practice::frames::hit_level_text(0x041f);
	const auto level = pbd::practice::attack_info_text(verified);
	check(level[2].value == verified.hit_level,
		"a read level shows by name, with a shorter label for a wide value");
	verified.hit_level = {};
	verified.on_block = 3;
	check(pbd::practice::frame_data_text(verified)[1].value == "+3", "a positive recovery shows its sign");
	verified.on_block.reset();
	verified.on_hit = 0;
	check(pbd::practice::frame_data_text(verified)[0].value == "10" && pbd::practice::frame_data_text(verified)[1].value == "0",
		"move startup and an observed even hit retain their separate units");
	verified.on_hit.reset();
	verified.on_whiff = -17;
	check(pbd::practice::frame_data_text(verified)[1].value == "-17", "a whiff shows its recovery relative to the opponent");
	verified.on_whiff.reset();
	verified.result_label = "Launch";
	check(pbd::practice::frame_data_text(verified)[1].value == "Launch" && pbd::practice::frame_data_text(verified)[0].value == "10",
		"a contact without a plain advantage shows its label, and the startup stays");
	verified.on_hit = 5;
	check(pbd::practice::frame_data_text(verified)[1].value == "+5", "a number wins over a label");
}

PBD_TEST(PbdPracticeDisplay, OnlyTheFightPhaseOnTheFightSceneIsThePracticeFight)
{
	check(!pbd::practice::snapshot{}.fight_live, "nothing shows before a fight boundary has been read");
	check(pbd::practice::practice_fight(10, 17, 17), "Practice's fight is pending phase 17 on scene 17");
	check(!pbd::practice::practice_fight(10, 17, 5), "VS's fight phase 5 is not Practice's");
	check(!pbd::practice::practice_fight(10, 12, 17), "the loading scene already reads phase 17 before the arena exists");
	check(!pbd::practice::practice_fight(4, 17, 17) && !pbd::practice::practice_fight(10, 17, 37),
		"another mode, or any other phase (a K.O.), is not the Practice fight");
}

PBD_TEST(PbdPracticeDisplay, HitsAndComboDamageFollowTheLatestCombo)
{
	// Hits and Combo Damage follow the latest combo, as the stock counter does: a player's 3-hit, 22-damage combo
	// reads 3 and 22 however many hits came before it.
	using pbd::practice::combo_tracker;
	const auto feed = [](combo_tracker& combo, std::initializer_list<std::uint32_t> dealt, std::optional<bool> rest)
	{
		for (const auto each : dealt)
			combo.frame(each, rest);
	};
	combo_tracker combo;
	for (int earlier = 0; earlier < 147; ++earlier)
	{
		combo.frame(8, std::nullopt);
		for (int f = 0; f < 50; ++f)
			combo.frame(0, std::nullopt);
	}
	check(!combo.active && combo.hits == 1, "147 jabs spaced out are 147 one-hit combos, not a 147-hit count");
	feed(combo, {10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5}, false);
	check(combo.active && combo.hits == 3 && combo.damage == 22, "three hits before the dummy recovers are one 3-hit, 22-damage combo");
	feed(combo, {0, 0, 0, 0}, true);
	check(!combo.active && combo.hits == 3 && combo.damage == 22, "back at rest the combo ends, and its values stay to read");
	combo.frame(9, false);
	check(combo.active && combo.hits == 1 && combo.damage == 9, "the next hit starts the count again");
	// A rest reading inside the input delay is too fresh to end a combo; without a reading a long pause ends it.
	combo_tracker fresh;
	fresh.frame(10, false);
	fresh.frame(0, true);
	check(fresh.active, "a rest reading on the frame after a hit does not end the combo");
	combo_tracker juggle;
	juggle.frame(12, std::nullopt);
	for (std::uint32_t f = 0; f < pbd::practice::combo_gap_frames; ++f)
		juggle.frame(0, std::nullopt);
	juggle.frame(15, std::nullopt);
	check(juggle.active && juggle.hits == 2 && juggle.damage == 27, "without a reading, a juggle's wait for its next hit stays one combo");
	for (std::uint32_t f = 0; f <= pbd::practice::combo_gap_frames; ++f)
		juggle.frame(0, std::nullopt);
	check(!juggle.active, "and a longer pause ends it");
	juggle.reset();
	check(!juggle.active && juggle.hits == 0 && juggle.damage == 0, "a restart clears it");
	combo_tracker stomped;
	stomped.frame(10, false);
	stomped.frame(8, false);
	stomped.ground();
	stomped.ground();
	check(!stomped.active && stomped.hits == 2 && stomped.damage == 18, "hits on the floor are no part of the combo before them");
	stomped.frame(5, false);
	check(stomped.active && stomped.hits == 1 && stomped.damage == 5, "a hit that lifts them again starts its own count");
	combo_tracker stuck;
	stuck.frame(10, false);
	for (std::uint32_t f = 0; f < pbd::practice::combo_cap_frames; ++f)
		stuck.frame(0, false);
	check(stuck.active, "a dummy still down keeps its combo open for the cap");
	stuck.frame(0, false);
	stuck.frame(6, false);
	check(stuck.active && stuck.hits == 1 && stuck.damage == 6, "a reading stuck away from rest ends the combo at the cap");
	// Ganryu's u/f+1 on a crouching dummy, then d/f+2: the stagger can guard before the second hit lands.
	combo_tracker stagger;
	stagger.frame(15, false);
	for (int f = 0; f < 39; ++f)
		stagger.frame(0, false);
	stagger.frame(20, false, true);
	check(stagger.active && stagger.hits == 1 && stagger.damage == 20, "a hit the dummy could have guarded starts a new combo");
	stagger.frame(8, false);
	check(stagger.hits == 2 && stagger.damage == 28, "and the next one it could not guard joins it");
	stagger.wall(1);
	check(stagger.hits == 2 && stagger.damage == 29, "the wall adds its damage without a hit");
	stagger.reset();
	stagger.wall(1);
	check(!stagger.active && !stagger.damage, "and starts no combo of its own");
}

PBD_TEST(PbdPracticeDisplay, ThePanelsNeverCoverTheGamesHudOrEachOther)
{
	// The panels' layout: side by side along the bottom, clear of the game's top HUD and combo counter on either side, of
	// a shown command history column and of the control bar, inside the canvas, and never meeting the other side's.
	using namespace pbd::practice;
	// The game's own things on the 1280x720 canvas. The top HUD runs down to the Practice damage line under the name (y 130
	// to 152); the recording prompt stands at the bottom right (about x 960 to 1260, y 615 to 665), and neither side may
	// reach its height, so the panels stay level.
	constexpr panel_rect game_top_hud{0.f, 0.f, 640.f, 160.f}, game_combo_counter{0.f, 200.f, 520.f, 270.f};
	constexpr panel_rect game_capture_prompt{960.f, 612.f, 300.f, 56.f};
	for (const bool history : {false, true})
		for (const bool info : {false, true})
			for (const bool data : {false, true})
			{
				std::vector<panel_rect> all;
				for (std::size_t side = 0; side < 2; ++side)
				{
					const auto placed = place_panels(side, history, info, data);
					check(placed.attack_info.has_value() == info && placed.frame_data.has_value() == data, "a panel shows only when it is on");
					const panel_rect hud = side ? mirrored(game_top_hud) : game_top_hud, combo = side ? mirrored(game_combo_counter) : game_combo_counter;
					const panel_rect column = side ? mirrored(history_column) : history_column;
					for (const auto& rect : {placed.attack_info, placed.frame_data})
					{
						if (!rect)
							continue;
						check(!rect->overlaps(hud) && !rect->overlaps(combo) && (!history || !rect->overlaps(column)),
							"no panel covers the game's HUD or a shown command history");
						check(!rect->overlaps(game_capture_prompt) && !rect->overlaps(mirrored(game_capture_prompt)),
							"no panel covers the game's COMMAND CAPTURE prompt, and both sides stay level");
						check(rect->x >= 0.f && rect->x + rect->w <= 1280.f && rect->y >= 0.f && rect->y + rect->h <= pbd::control_bar::top,
							"every panel stays on the canvas, above the control bar");
						check(side ? rect->x >= 640.f : rect->x + rect->w <= 640.f, "each side keeps to its half");
						all.push_back(*rect);
					}
					if (placed.attack_info && placed.frame_data)
						check(side ? placed.frame_data->x + placed.frame_data->w <= placed.attack_info->x :
									 placed.attack_info->x + placed.attack_info->w <= placed.frame_data->x,
							"Attack Info sits nearest the screen edge");
				}
				for (std::size_t a = 0; a < all.size(); ++a)
					for (std::size_t b = a + 1; b < all.size(); ++b)
						check(!all[a].overlaps(all[b]), "no two panels overlap");
			}
	const auto p1 = place_panels(0, true, true, true);
	check(p1.attack_info->x == 176.f && p1.attack_info->y == 472.f && p1.frame_data->y + p1.frame_data->h == panels_bottom &&
			  p1.attack_info->y + p1.attack_info->h == panels_bottom,
		"P1's panels: right of its history, along the bottom; Frame Data is two rows tall");
	for (const bool history : {false, true})
		for (std::size_t side = 0; side < 2; ++side)
		{
			const auto rect = *place_panels(side, history, false, true, replay_panels_bottom).frame_data;
			const panel_rect wins{0.f, 550.f, 1280.f, 62.f};
			check(!rect.overlaps(wins) && !rect.overlaps(side ? mirrored(game_combo_counter) : game_combo_counter),
				"replay frame data sits between the combo counter and WINS streak on both sides");
			check(!history || !rect.overlaps(side ? mirrored(history_column) : history_column),
				"raising replay frame data keeps it clear of command history");
		}
}

PBD_TEST(PbdPracticeDisplay, AReaderNeverSeesHalfAPublication)
{
	pbd::practice::publish({});
	std::atomic<bool> done{false}, coherent{true};
	std::latch first{1}, sampled{1};
	std::jthread writer([&]
		{
			pbd::test::release_on_exit published([&] { first.count_down(); });
			const bool completed = pbd::try_optional([&]
			{
				for (std::uint32_t generation = 1; generation <= 1000; ++generation)
				{
					pbd::practice::snapshot value;
					value.active = true;
					value.menu_generation = generation;
					value.section = std::to_string(generation);
					value.fighters[0].damage = generation;
					value.fighters[1].damage = generation;
					pbd::practice::publish(value);
					if (generation == 1)
					{
						published.finish();
						sampled.wait();
					}
				}
			});
			if (!completed)
				coherent.store(false);
			done.store(true);
		});
	pbd::test::release_on_exit unblock([&] { sampled.count_down(); });
	first.wait();
	do
	{
		const auto value = pbd::practice::load();
		if (!sampled.try_wait())
		{
			check(value.active && value.menu_generation == 1);
			unblock.finish();
		}
		if (value.active && (value.section != std::to_string(value.menu_generation) ||
								value.fighters[0].damage != value.menu_generation || value.fighters[1].damage != value.menu_generation))
			coherent.store(false);
	} while (!done.load());
	writer.join();
	const auto last = pbd::practice::load();
	check(last.active && last.menu_generation == 1000 && last.section == "1000" &&
		last.fighters[0].damage == 1000 && last.fighters[1].damage == 1000);
	check(coherent.load(), "reader must receive one coherent generation during concurrent publication");
	pbd::practice::publish({});
}

PBD_TEST(PbdPracticeDisplay, OnlyTheStockCounterAndComboLettersMakeRoomForTheIndicators)
{
	// COUNTER, then the combo's caption and digits, then its one- to four-digit forms.
	const std::vector<std::uint64_t> hidden{0x2fa94, 0x2faa8, 0x2fc78, 0x2fca8, 0x2fcc4, 0x2fce0, 0x2fd14, 0x2fd38, 0x2fd44, 0x2fd58,
		0x2fd6c, 0x3006c, 0x30090, 0x300a0, 0x300b0, 0x3010c, 0x3017c};
	std::vector<std::uint64_t> found;
	// Every call in the code that draws Attack Data; its other rows are among them.
	for (std::uint64_t returns_to = 0x2e000; returns_to < 0x31000; returns_to += 4)
		if (pbd::practice::punish::stock_indicator(returns_to))
			found.push_back(returns_to);
	pbd::test::check(found == hidden);
}
