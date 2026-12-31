#include "pbd_test.h"

#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"

#include <array>
#include <cstdint>
#include <string>

using pbd::test::check;

PBD_TEST(PbdPracticeStart, ARequestNamesACharacterRowAndAStageOfTheGame)
{
	using namespace pbd::practice::start;
	const auto parsed = parse(R"({"schema":"pbd-practice-start-1","id":"one","characterId":"jin_kazama","characterRow":26,"costume":0,"stage":23})");
	check(parsed.value && parsed.value->character_row == 26u, "a bounded preset request carries a reviewed row");
	check(!parse(R"({"schema":"pbd-practice-start-1","id":"one","characterId":"jin_kazama","characterRow":85,"costume":0,"stage":23})").value,
		"an out-of-range resource row cannot reach the stock loader");
	const std::string jin = R"({"schema":"pbd-practice-start-1","id":"one",)"
							R"("characterId":"jin_kazama","characterRow":26,"costume":0,)";
	check(!parse(jin + R"("stage":14})").value, "a stage outside the supported pool is refused");
	check(parse(jin + R"("stage":0})").value.has_value(), "an Original-row stage is a Practice stage");
}

PBD_TEST(PbdPracticeStart, ACostumeComesFromTheGamesOwnTable)
{
	using namespace pbd::practice::start;
	pbd::hidden_selection::tables tables;
	tables.verified = true;
	tables.availability = 0x7ffffffffull;
	tables.grid[5].character = 9;
	for (const std::uint32_t row : {25u, 26u, 27u})
		tables.characters[row].character = 9;
	tables.costumes[9].rows = {25, 26, 27};
	tables.buttons[10] = 0;
	tables.buttons[11] = 1;
	tables.buttons[12] = 2;
	request wanted;
	wanted.character_row = 26;
	wanted.stage = 23;
	check(resolve(wanted, tables, 25)->rows == std::array<std::uint32_t, 2>{26, 25}, "default costume preserves the reviewed row and default dummy");
	wanted.costume = 1;
	check(resolve(wanted, tables, 25)->rows[0] == 25u, "an alternate comes from the live verified costume table");
	check(resolve(wanted, tables, 25)->rows[1] == 26u, "a mirror dummy uses a different verified costume from the player");
	wanted.costume = 2;
	check(resolve(wanted, tables, 84)->rows == std::array<std::uint32_t, 2>{27, 25},
		"an invalid default dummy falls back to a distinct costume of the selected fighter");
	wanted.costume = 3;
	check(!resolve(wanted, tables, 25), "an unavailable costume is never guessed from adjacent rows");
}

PBD_TEST(PbdPracticeStart, TheStartHoldsBothControllersUntilItIsReleased)
{
	using namespace pbd::practice::start;
	state entry;
	entry.input_held = true;
	check(entry.holds_port(0) && entry.holds_port(1) && !entry.holds_port(2), "startup holds both ports neutral during the direct resource load");
	entry.input_held = false;
	check(!entry.holds_port(0) && !entry.holds_port(1), "normal controller ownership resumes after startup releases");
}

PBD_TEST(PbdPracticeStart, AStartIsReadyAfterThreeFramesOfTheAskedFight)
{
	using namespace pbd::practice::start;
	watch sample{{{26, 25}, 23}};
	snapshot now{10, 3, 44, 23, 0, {26, 25}, false};
	check(sample.step(now) == progress::waiting, "a selector is not a verified Practice fight");
	now.scene = now.pending = 17;
	now.models_ready = true;
	for (std::uint32_t counter = 0; counter < 3; ++counter)
	{
		now.counter = counter;
		check(sample.step(now) == progress::waiting, "all three advancing frames must be observed");
	}
	now.counter = 3;
	check(sample.step(now) == progress::ready, "matching live actors and three advancing frames admit the start");
	now.rows[1] = 0;
	check(sample.step(now) == progress::refused, "a wrong dummy cannot acknowledge a requested Practice fight");
	now.rows[1] = 25;
	now.mode = 4;
	check(sample.step(now) == progress::refused, "an online fight cannot acknowledge a Practice start");
}

PBD_TEST(PbdPracticeStart, APartialSceneReadRestartsTheFightCountWithoutRefusing)
{
	using namespace pbd::practice::start;
	watch sample{{{26, 25}, 23}};
	snapshot now{10, 17, 17, 23, 0, {26, 25}, true};
	for (now.counter = 0; now.counter < 3; ++now.counter)
		check(sample.step(now) == progress::waiting);
	check(sample.advancing == 2);
	check(sample.step(snapshot{.scene_read = false}) == progress::waiting);
	check(!sample.advancing && !sample.previous);
	for (; now.counter < 6; ++now.counter)
		check(sample.step(now) == progress::waiting);
	check(sample.step(now) == progress::ready);
}

PBD_TEST(PbdPracticeStart, OnlyTheFirstCharacterSelectIsTheStartsBoundary)
{
	using namespace pbd::practice::start;
	check(selection_boundary(10, 3, 44, 6, 14), "the initial Practice selector has its own manager state and resource context");
	check(!selection_boundary(10, 3, 44, 4, 14) && !selection_boundary(10, 3, 44, 6, 10) && !selection_boundary(14, 3, 44, 6, 14),
		"fight manager state, display mode and resource context are not interchangeable");
}
