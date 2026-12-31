#include "pbd_test_directory.h"
#include "release_on_exit.h"

#include "Emu/PBD/core/practice/pbd_practice_store.h"
#include "Emu/PBD/emulator/practice/pbd_practice_memory.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <future>
#include <latch>
#include <map>
#include <optional>
#include <utility>

using pbd::test::check;

namespace
{
	using namespace pbd::practice_store;
	using pbd::practice::movement::preset;

	profile full_profile()
	{
		profile value;
		value.mode = pbd::practice::training_mode::defense;
		value.displays.p1_history = false;
		value.displays.frame_data = false;
		value.displays.movement_streaks = false;
		value.displays.training_overlay = false;
		value.restart = restart_position::right_wall;
		value.options = game_options{10, 1, 0, 2, 1};
		auto& wavedash_dummy = value.dummies[13];
		wavedash_dummy.offense = {preset::wavedash, 8, {pbd::practice::after_contact::action, 2}, pbd::practice::contact_counted::blocks, 3};
		wavedash_dummy.defense = {preset::backdash_cancel, 2, pbd::practice::movement::wavedash_end::back,
			pbd::practice::movement::dash_end::stop_first};
		value.dummies[0].offense.movement = preset::crouch;
		return value;
	}
	std::string changed(std::string text, std::string_view from, std::string_view to)
	{
		const auto at = text.find(from);
		check(at != std::string::npos, "fixture text");
		return text.replace(at, from.size(), to);
	}
	std::size_t count(const std::filesystem::path& root, std::string_view prefix)
	{
		std::size_t found = 0;
		for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
			found += entry.path().filename().string().starts_with(prefix) ? 1 : 0;
		return found;
	}
} // namespace

PBD_TEST(PbdPracticeStore, PracticeFaultIsReadyAtExitInTheMenuChannel)
{
	const pbd::test::temporary_directory dir;
	const auto file = dir.path / "practice-ended.json";
	check(!commit_fault({}, "reset_failed") && !commit_fault(dir.path, "") && !std::filesystem::exists(file));
	for (const std::string reason : {"stage_load_failed", "stage_load_partial", "reset_failed"})
	{
		check(commit_fault(dir.path, reason));
		const auto text = pbd::json::read_text(file);
		check(text.value && *text.value == "{\"schema\":\"pbd-practice-ended-1\",\"reason\":\"" + reason + "\"}\n");
		check(!std::filesystem::exists(dir.path / "practice-ended.json.tmp"));
	}
	check(!commit_fault(file, "reset_failed"));
}

PBD_TEST(PbdPracticeStore, RecordedWordsReadBackAsWritten)
{
	const std::vector<u16> words{0x0000, 0x4000, 0xc0ff, 0x1234, 0xffff};
	const auto text = encode_words(words);
	check(text == "AAAAQP_ANBL__w", "low byte first, as every stored recording holds them");
	check(decode_words(text) == words && decode_words("") == std::vector<u16>{} && encode_words({}).empty());
	for (std::size_t size = 0; size < 7; ++size)
	{
		const std::vector<u16> some(words.begin(), words.begin() + std::min(size, words.size()));
		check(decode_words(encode_words(some)) == some);
	}
	check(!decode_words(text + "="));
	check(!decode_words(text.substr(0, text.size() - 1) + "+"));
	// One byte is not a word, a lone character is not a byte, and padding bits must be zero.
	check(!decode_words("AA") && !decode_words("A") && !decode_words("AAB"));
	check(decode_words("AAA") == std::vector<u16>{0});
}

PBD_TEST(PbdPracticeStore, AProfileReadsBackAsWritten)
{
	const auto value = full_profile();
	const auto text = serialize(value, "2026-01-01T00:00:00.000Z");
	const auto document = pbd::json::json_parser(text).parse();
	check(document.value && pbd::json::is(document.value->find("schema"), "pbd-practice-profile-1") && text.back() == '\n');
	const auto parsed = parse_profile(text);
	check(parsed.value && *parsed.value == value);
	// A fresh profile has no game options, and reads back the same.
	const auto fresh = parse_profile(serialize(profile{}, "x"));
	check(fresh.value && *fresh.value == profile{} && !fresh.value->options);
	// Restart Position names every choice but Remembered.
	for (u32 i = 0; i < restart_names.size(); ++i)
	{
		auto other = value;
		other.restart = static_cast<restart_position>(i);
		check(parse_profile(serialize(other, "x")).value->restart == other.restart);
	}
}

PBD_TEST(PbdPracticeStore, WakeupChoiceBelongsToEachDummy)
{
	using namespace pbd::practice;
	for (u32 option = 0; option < wakeup_option_count; ++option)
	{
		profile value;
		value.dummies[0].offense.wakeup = static_cast<wakeup_option>(option);
		value.dummies[13].offense.wakeup = wakeup_option::stay_down;
		const auto parsed = parse_profile(serialize(value, "x"));
		check(parsed.value && *parsed.value == value, "wake-up belongs to the dummy character across launches");
	}
	const auto older = parse_profile(R"({"schema":"pbd-practice-profile-1","dummies":{"0":{"offense":{}}}})");
	check(older.value && older.value->dummies.at(0).offense.wakeup == wakeup_option::stand_up, "older settings default to Stand Up");
	for (const auto invalid : {"-1", "15", "999999", "null", "true", "\"3\""})
	{
		const auto text = std::string(R"({"schema":"pbd-practice-profile-1","dummies":{"0":{"wakeup":)") + invalid + "}}}";
		const auto parsed = parse_profile(text);
		check(parsed.value && parsed.value->dummies.at(0).offense.wakeup == wakeup_option::stand_up, "invalid wake-up values use Stand Up");
	}
}

PBD_TEST(PbdPracticeStore, GuardChoiceAndRandomCounterHitAreRemembered)
{
	using pbd::practice::guard_option;
	for (u32 option = 0; option < pbd::practice::guard_option_count; ++option)
		for (const bool random : {false, true})
		{
			auto value = full_profile();
			value.guard = static_cast<guard_option>(option);
			value.counter_hit_random = random;
			const auto parsed = parse_profile(serialize(value, "x"));
			check(parsed.value && *parsed.value == value, "the guard choice and Counter Hit's Random come back next launch");
		}
	const auto older = parse_profile(R"({"schema":"pbd-practice-profile-1"})");
	check(older.value && older.value->guard == guard_option::game && !older.value->counter_hit_random,
		"a profile from before them keeps the stock options");
	for (const auto invalid : {"-1", "3", "999999", "null", "true", "\"1\"", "1.5"})
	{
		const auto parsed = parse_profile(std::string(R"({"schema":"pbd-practice-profile-1","dummyGuard":)") + invalid + "}");
		check(parsed.value && parsed.value->guard == guard_option::game, "an invalid guard choice is the stock guard");
	}
	for (const auto invalid : {"1", "0", "null", "\"true\"", "[]"})
	{
		const auto parsed = parse_profile(std::string(R"({"schema":"pbd-practice-profile-1","counterHitRandom":)") + invalid + "}");
		check(parsed.value && !parsed.value->counter_hit_random, "only true turns Counter Hit's Random on");
	}
}

PBD_TEST(PbdPracticeStore, ThrowEscapeBelongsToEachDummy)
{
	using namespace pbd::practice;
	for (u32 option = 0; option < throw_escape_option_count; ++option)
	{
		profile value;
		value.dummies[0].offense.throw_escape = static_cast<throw_escape_option>(option);
		value.dummies[13].offense.throw_escape = throw_escape_option::random;
		const auto parsed = parse_profile(serialize(value, "x"));
		check(parsed.value && *parsed.value == value, "Throw Escape belongs to the dummy character across launches");
	}
	const auto older = parse_profile(R"({"schema":"pbd-practice-profile-1","dummies":{"0":{"wakeup":2}}})");
	check(older.value && older.value->dummies.at(0).offense.throw_escape == throw_escape_option::none &&
			  older.value->dummies.at(0).offense.wakeup == wakeup_option::back_roll,
		"older settings default to None and keep their Wake-up");
	for (const auto invalid : {"-1", "3", "999999", "null", "true", "\"1\""})
	{
		const auto text = std::string(R"({"schema":"pbd-practice-profile-1","dummies":{"0":{"throwEscape":)") + invalid + "}}}";
		const auto parsed = parse_profile(text);
		check(parsed.value && parsed.value->dummies.at(0).offense.throw_escape == throw_escape_option::none, "invalid values use None");
	}
}

PBD_TEST(PbdPracticeStore, ABrokenLastPickKeepsTheOtherSettings)
{
	const pbd::test::temporary_directory dir;
	auto expected = full_profile();
	const auto text = changed(serialize(expected, "x"), "\"trainingMode\":",
		"\"lastPick\":{\"playerRow\":37,\"dummyRow\":69,\"stage\":17},\"trainingMode\":");
	expected.pick = last_pick{37, 69, 17};
	check(commit_text(profile_path(dir.path), text));
	const auto loaded = load_profile(dir.path);
	check(loaded.state == load_state::loaded && loaded.value == expected);
	check(parse_profile(serialize(loaded.value, "x")).value == expected);
	for (const auto& invalid : {R"({"playerRow":85,"dummyRow":69,"stage":17})", R"({"playerRow":37,"dummyRow":-1,"stage":17})",
			 R"({"playerRow":37,"dummyRow":69,"stage":256})", R"({"playerRow":37,"stage":17})"})
	{
		const auto rejected = parse_profile(changed(text, R"({"playerRow":37,"dummyRow":69,"stage":17})", invalid));
		check(rejected.value && !rejected.value->pick && rejected.value->options == expected.options,
			"an invalid remembered selection cannot discard the remaining settings");
	}
}

PBD_TEST(PbdPracticeStore, ProfileWithoutTrainingOverlayShowsIt)
{
	// A profile saved before Training Overlay existed shows the overlay and keeps each display's own choice.
	auto expected = full_profile();
	const auto text = changed(serialize(expected, "x"), "\"trainingOverlay\":false,", "");
	expected.displays.training_overlay = true;
	const auto parsed = parse_profile(text);
	check(parsed.value && *parsed.value == expected);
	check(parsed.value && !parsed.value->displays.p1_history && !parsed.value->displays.frame_data && !parsed.value->displays.movement_streaks);
}

PBD_TEST(PbdPracticeStore, AProfileValueOutOfRangeBecomesAnAllowedOne)
{
	const auto text = serialize(full_profile(), "x");
	const auto read = [](const std::string& value)
	{
		const auto parsed = parse_profile(value);
		check(parsed.value, "profile read");
		return *parsed.value;
	};
	check(read(changed(text, "\"wavedashSpeed\":8", "\"wavedashSpeed\":99")).dummies[13].offense.wavedash_speed == 8);
	check(read(changed(text, "\"wavedashSpeed\":2", "\"wavedashSpeed\":0")).dummies[13].defense.wavedash_speed == 2);
	check(read(changed(text, "\"movement\":1,", "\"movement\":50,")).dummies[13].offense.movement == preset::jump_back);
	check(read(changed(text, "\"reactionKind\":2", "\"reactionKind\":77")).dummies[13].offense.reaction.kind == pbd::practice::after_contact::moves);
	check(read(changed(text, "\"reactionKind\":2", "\"reactionKind\":\"two\"")).dummies[13].offense.reaction.kind == pbd::practice::after_contact::none);
	check(read(changed(text, "\"reactionSlot\":2", "\"reactionSlot\":12")).dummies[13].offense.reaction.slot == 7);
	check(read(changed(text, "\"counted\":0", "\"counted\":9")).dummies[13].offense.counted == pbd::practice::contact_counted::either);
	check(read(changed(text, "\"times\":3", "\"times\":0")).dummies[13].offense.times == 1);
	check(read(changed(text, "\"times\":3", "\"times\":-2")).dummies[13].offense.times == 1);
	check(read(changed(text, "\"wavedashEnd\":2", "\"wavedashEnd\":7")).dummies[13].defense.wavedash_end ==
		  pbd::practice::movement::wavedash_end::back);
	check(read(changed(text, "\"dummyAction\":10", "\"dummyAction\":15")).options == game_options{10, 1, 0, 2, 1});
	check(read(changed(text, "\"attackData\":2", "\"attackData\":7")).options == game_options{10, 1, 0, 2, 1});
	check(read(changed(text, "\"attackData\":2", "\"attackData\":0")).options == game_options{10, 1, 0, 1, 1},
		"old hidden-HUD values restore the normal game's HUD without changing any other Practice option");
	// A partial set of game options cannot be restored at once, so none is kept.
	check(!read(changed(text, "\"hitAnalysis\":1", "\"hitHistory\":1")).options);
	check(read(changed(text, "\"right_wall\"", "\"remembered\"")).restart == restart_position::centre);
	check(read(changed(text, "\"defense\",\"display\"", "\"cpu\",\"display\"")).mode == pbd::practice::training_mode::offense);
	check(read(changed(text, "\"p1History\":false", "\"p1History\":0")).displays.p1_history);
	// Dummy keys are base characters in decimal.
	for (const auto key : {"35", "abc", "013", "-1", ""})
		check(!read(changed(text, "\"13\":", std::string("\"") + key + "\":")).dummies.contains(13), key);
	check(read(changed(text, "\"13\":", "\"34\":")).dummies.contains(34));
	check(read(changed(text, "\"13\":{", "\"12\":7,\"13\":{")).dummies.size() == 2);
	// Unreadable documents and other schemas are refused.
	check(parse_profile("{").error.size() && parse_profile("[]").error == "bad_schema");
	check(parse_profile(changed(text, "pbd-practice-profile-1", "pbd-practice-profile-2")).error == "bad_schema");
	check(parse_profile(changed(text, "\"schema\":", "\"schema\":1,\"x\":")).error == "bad_schema");
}

PBD_TEST(PbdPracticeStore, ANewDummyCannotSaveDefaultsOverThePlayersOptions)
{
	memory store;
	store.saved.options = game_options{10, 1, 0, 1, 1};
	std::optional<game_options> live;
	unsigned reads = 0;
	const auto save = [&]
	{
		return store.options_to_save(2, [&] { ++reads; return live; });
	};
	store.applied_match = 1;
	check(save() == store.saved.options && !reads);
	store.applied_match = 2;
	store.restore = 0;
	check(save() == store.saved.options && !reads);
	store.finish_restore(false);
	check(save() == store.saved.options && reads == 1u);
	live = game_options{0, 0, 0, 1, 0};
	check(save() == store.saved.options && save() == store.saved.options);
	(*live)[0] = 1;
	check(save() == live);
	(*live)[0] = 0;
	check(save() == live, "the player chose the default again");
}

PBD_TEST(PbdPracticeStore, LiveOptionsStaySafeAcrossSelections)
{
	const game_options initial{10, 1, 0, 0, 1};
	const game_options expected{10, 1, 0, 1, 1};
	const pbd::test::temporary_directory dir;
	memory store;
	store.root = dir.path;
	profile settings;
	settings.options = initial;
	for (int selection = 0; selection < 2; ++selection)
	{
		store.autosave(settings, std::nullopt, "x");
		check(store.saved.options == expected, "the live cache cannot restore the hidden-HUD value");
		settings = store.saved;
	}
	settings.options = game_options{10, 1, 0, 2, 1};
	store.autosave(settings, std::nullopt, "x");
	check(store.saved.options == settings.options, "valid options and all other settings remain unchanged");
}

PBD_TEST(PbdPracticeStore, RecordingsReadBackAsWritten)
{
	auto value = empty_recordings(13);
	value.interval = 1;
	for (u32 i = 0; i < slot_count; ++i)
	{
		// Synthetic takes: vary the neutral runs and alternate directions by slot.
		auto& out = value.slots[i];
		out.leading_neutral = i + 1;
		out.trailing_neutral = i % 3;
		out.words.assign(out.leading_neutral, 0);
		out.words.insert(out.words.end(), i + 2, i % 2 ? pbd::pad_bits::down : pbd::pad_bits::up);
		out.words.push_back(0);
		out.words.insert(out.words.end(), 2 * i + 1, pbd::pad_bits::left | pbd::pad_bits::cross);
		out.words.insert(out.words.end(), out.trailing_neutral, 0);
		out.frequency = i + 1;
		out.name = "Take " + std::to_string(i + 1);
	}
	value.slots[5].trim = false;
	const auto text = serialize(value, "2026-01-01T00:00:00.000Z");
	const auto parsed = parse_recordings(text, 13);
	check(parsed.value && *parsed.value == value);
	check(parse_recordings(text, 12).error == "bad_character");
	check(parse_recordings(changed(text, "pbd-practice-recordings-1", "pbd-practice-recordings-9"), 13).error == "bad_schema");
	// Eight full takes stay near 40 KB, well inside the reader's limits.
	auto full = empty_recordings(0);
	for (auto& each : full.slots)
		each.words.assign(max_take_words, 0xc0ff);
	const auto large = serialize(full, "x");
	check(large.size() < 41000 && parse_recordings(large, 0).value == full);
}

// Older versions also wrote an enabled flag and an interval for each slot.
PBD_TEST(PbdPracticeStore, RecordingsOfOlderVersionsLoad)
{
	auto value = empty_recordings(13);
	value.interval = 0;
	value.slots[0].words = {0x8000, 0x8040};
	value.slots[0].trim = false;
	value.slots[0].frequency = 4;
	auto text = changed(serialize(value, "x"), "\"trim\":false,", "\"trim\":false,\"enabled\":false,");
	text = changed(text, "\"frequency\":4", "\"frequency\":4,\"interval\":2");
	const auto parsed = parse_recordings(text, 13);
	check(parsed.value && *parsed.value == value, "the take, its trim and its frequency survive the two old fields");
	check(serialize(*parsed.value, "x") == serialize(value, "x"), "the next save leaves the old fields out");
}

PBD_TEST(PbdPracticeStore, ARecordingsBrokenValuesAreCutToFit)
{
	auto value = empty_recordings(5);
	value.slots[0].words.assign(10, 0x4000);
	value.slots[0].leading_neutral = 2;
	value.slots[0].trailing_neutral = 3;
	value.slots[0].stop_chord = 4;
	const auto text = serialize(value, "x");
	const auto read = [](const std::string& source)
	{
		const auto parsed = parse_recordings(source, 5);
		check(parsed.value, "recordings read");
		return *parsed.value;
	};
	check(read(text) == value);
	// Counts are cut to fit the take: the stop chord first, then the leading and trailing neutral frames.
	const auto longer_chord = changed(text, "\"stopChord\":4", "\"stopChord\":8");
	const auto fitted = read(changed(longer_chord, "\"trailingNeutral\":3", "\"trailingNeutral\":9"));
	check(fitted.slots[0].stop_chord == 8 && fitted.slots[0].leading_neutral == 2 && fitted.slots[0].trailing_neutral == 0);
	check(read(changed(text, "\"stopChord\":4", "\"stopChord\":40")).slots[0].stop_chord == 10);
	check(read(changed(text, "\"frequency\":1}", "\"frequency\":12}")).slots[0].frequency == 10);
	check(read(changed(text, "\"interval\":3", "\"interval\":9")).interval == 3);
	// Words that do not decode leave the slot empty; a longer take is cut at the recording limit.
	const auto bad = read(changed(text, "\"words\":\"", "\"words\":\"*"));
	check(bad.slots[0].words.empty() && bad.slots[0].stop_chord == 0 && bad.slots[0].leading_neutral == 0);
	auto longer = value;
	longer.slots[0].words.assign(max_take_words + 7, 0x1000);
	check(read(serialize(longer, "x")).slots[0].words.size() == max_take_words);
	// A name must be plain text of 1 to 32 bytes.
	check(read(changed(text, "\"name\":\"Slot 1\"", "\"name\":\"\"")).slots[0].name == "Slot 1");
	check(read(changed(text, "\"name\":\"Slot 1\"", "\"name\":\"a\\nb\"")).slots[0].name == "Slot 1");
	check(read(changed(text, "\"name\":\"Slot 1\"", "\"name\":\"Low sweep punish\"")).slots[0].name == "Low sweep punish");
	// Missing slots are empty, and only eight are read.
	const auto short_list = read(changed(text, "\"slots\":[", "\"slots\":[{},"));
	check(short_list.slots[0].words.empty() && short_list.slots[1].words.size() == 10);
}

PBD_TEST(PbdPracticeStore, ReactionNeedsARecordedSlot)
{
	auto slots = empty_recordings(1);
	slots.slots[2].words = {0x4000};
	using pbd::practice::after_contact;
	offense_rows rows;
	rows.reaction = {after_contact::action, 2}; // Dummy Action 3
	drop_empty_reaction(rows, slots);
	check(rows.reaction == pbd::practice::contact_reaction{after_contact::action, 2});
	rows.reaction = {after_contact::action, 3}; // Dummy Action 4, empty
	drop_empty_reaction(rows, slots);
	check(rows.reaction == pbd::practice::contact_reaction{});
	rows.reaction = {after_contact::movement, 0, pbd::practice::movement::reaction_input::fuzzy_duck}; // an input needs no slot
	drop_empty_reaction(rows, slots);
	check(rows.reaction.kind == after_contact::movement && rows.reaction.input == pbd::practice::movement::reaction_input::fuzzy_duck);
}

PBD_TEST(PbdPracticeStore, OlderActionAfterAHitOrBlockKeepsItsChoice)
{
	using pbd::practice::after_contact;
	using pbd::practice::contact_reaction;
	using pbd::practice::movement::reaction_input;
	const auto offense = [](std::string fields)
	{
		const auto parsed = parse_profile(R"({"schema":"pbd-practice-profile-1","dummies":{"13":{"offense":{)" + fields + "}}}}");
		check(parsed.value, "profile read");
		return parsed.value->dummies.at(13).offense;
	};
	// Before reactionKind the row was one option: 0 None, 1 the Movement row's movement, 2 to 9 Dummy Action 1 to 8.
	check(offense(R"("afterContact":0)").reaction == contact_reaction{}, "None stays None");
	check(offense(R"("afterContact":4)").reaction == contact_reaction{after_contact::action, 2}, "Dummy Action 3 stays Dummy Action 3");
	check(offense(R"("afterContact":9)").reaction == contact_reaction{after_contact::action, 7}, "Dummy Action 8 stays Dummy Action 8");
	check(offense(R"("movement":6,"afterContact":1)").reaction == contact_reaction{after_contact::movement, 0, reaction_input::sidestep_right},
		"a sidestep after contacts becomes the Sidestep Right input");
	check(offense(R"("movement":9,"afterContact":1)").reaction == contact_reaction{after_contact::movement, 0, reaction_input::crouch},
		"a crouch after contacts becomes the Crouch input");
	check(offense(R"("movement":4,"afterContact":1)").reaction == contact_reaction{after_contact::movement, 0, reaction_input::backdash},
		"a backdash after contacts becomes the Backdash input");
	check(
		offense(R"("movement":1,"afterContact":1)").reaction == contact_reaction{} && offense(R"("movement":1,"afterContact":1)").movement == preset::wavedash,
		"a technique has no input to become, so the row is None and the technique plays on its own");
	check(offense(R"("afterContact":1,"reactionKind":0)").reaction == contact_reaction{}, "the new fields win over the old one");
	// The new fields round-trip.
	profile value;
	value.dummies[3].offense.reaction = {after_contact::movement, 0, reaction_input::fuzzy_duck};
	value.dummies[4].offense.reaction = {after_contact::action, 5};
	value.dummies[5].offense.reaction = {after_contact::moves};
	check(parse_profile(serialize(value, "x")).value == value, "every kind of reaction survives a reload");
}

PBD_TEST(PbdPracticeStore, ASlotKeepsItsMovesBesideItsRecording)
{
	auto value = empty_recordings(7);
	value.slots[1].moves = {12, 40};
	value.slots[2].words = {0x4000};
	value.slots[2].moves = {3};
	const auto text = serialize(value, "x");
	const auto parsed = parse_recordings(text, 7);
	check(parsed.value && *parsed.value == value, "a slot's moves and the recording kept beside them survive a reload");
	const auto document = pbd::json::json_parser(text).parse();
	check(document.value);
	const auto* slots = document.value->find("slots");
	check(slots && slots->kind == pbd::json::json_kind::array && slots->items.size() == value.slots.size());
	for (std::size_t i = 0; i < value.slots.size(); ++i)
		check((slots->items[i].find("moves") != nullptr) == !value.slots[i].moves.empty(), "only a slot with moves writes them");
	const auto broken = parse_recordings(changed(text, "[12,40]", "[12,12]"), 7);
	check(broken.value && broken.value->slots[1].moves.empty() && broken.value->slots[2].moves == std::vector<u32>{3},
		"a broken list of moves is dropped, and the slot keeps its recording");
	// A slot that has moves but no recording can be Offense's Recording reaction.
	using pbd::practice::after_contact;
	offense_rows rows;
	rows.reaction = {after_contact::action, 1};
	drop_empty_reaction(rows, value);
	check(rows.reaction == pbd::practice::contact_reaction{after_contact::action, 1}, "a slot with moves is not empty");
}

PBD_TEST(PbdPracticeStore, BusyFilesAreRetriedAndNeverMovedAsCorrupt)
{
	const pbd::test::temporary_directory dir;
	const auto file = dir.path / "profile.json";
	std::ofstream(file) << "saved";
	const auto parse = [](const std::string& text)
	{
		return pbd::json::result<std::string>{text, {}};
	};
	for (const bool locked : {false, true})
	{
		unsigned reads = 0;
		bool moved = false;
		const auto result = load_file(file, parse, std::string{}, [&](const auto&)
			{
				return moved = true;
			},
			[&](const auto& path, auto limit)
			{
				if (++reads < 4 || locked)
					return pbd::json::result<std::string>{{}, "read_failed"};
				return pbd::json::read_text(path, limit);
			});
		check(reads == (locked ? 6u : 4u) && !moved);
		if (locked)
			check(result.state == load_state::left_in_place && result.error == "read_failed");
		else
			check(result.state == load_state::loaded && result.value == "saved");
	}
}

PBD_TEST(PbdPracticeStore, FilesAreSetAsideWhenUnreadable)
{
	const pbd::test::temporary_directory dir;
	check(load_profile(dir.path).state == load_state::absent && load_recordings(dir.path, 3).state == load_state::absent);
	check(commit_text(profile_path(dir.path), serialize(full_profile(), "x")));
	check(commit_text(recordings_path(dir.path, 3), serialize(empty_recordings(3), "x")));
	check(std::filesystem::exists(dir.path / "recordings" / "3" / "autosave.json") && count(dir.path, "profile.json.tmp") == 0);
	const auto profile_read = load_profile(dir.path);
	check(profile_read.state == load_state::loaded && profile_read.value == full_profile());
	check(load_recordings(dir.path, 3).state == load_state::loaded);
	// Another character's file, a broken file and an oversized one are renamed aside, and Practice starts fresh.
	check(commit_text(recordings_path(dir.path, 4), serialize(empty_recordings(3), "x")));
	const auto other = load_recordings(dir.path, 4);
	check(other.state == load_state::set_aside && other.error == "bad_character" && other.value == empty_recordings(4));
	check(!std::filesystem::exists(recordings_path(dir.path, 4)) && count(dir.path, "autosave.unreadable-") == 1);
	check(commit_text(profile_path(dir.path), "{\"schema\":"));
	const auto broken = load_profile(dir.path);
	check(broken.state == load_state::set_aside && broken.value == profile{} && count(dir.path, "profile.unreadable-") == 1);
	check(commit_text(profile_path(dir.path), std::string(pbd::json::max_file_bytes + 1, ' ')));
	check(load_profile(dir.path).error == "file_too_large" && count(dir.path, "profile.unreadable-") == 2);
	check(load_profile(dir.path).state == load_state::absent);
}

// A damaged file that cannot be moved aside keeps what it holds, however often Practice saves in this run.
PBD_TEST(PbdPracticeStore, FilesThatCannotBeMovedAsideAreNotWrittenOver)
{
	const pbd::test::temporary_directory dir;
	const auto root = dir.path / "store";
	const std::string damaged = "{\"schema\":";
	const std::array files{profile_path(root), recordings_path(root, 3), set_path(dir.path, 3, 1)};
	for (const auto& file : files)
		check(commit_text(file, damaged));
	memory store;
	const auto report = store.load(root, [](const std::filesystem::path&)
		{
			return false;
		});
	check(!report.saved_profile && report.refused.size() == files.size());
	for (std::size_t i = 0; i < files.size(); ++i)
		check(report.refused[i].file == files[i] && !report.refused[i].set_aside);

	auto take = empty_recordings(3);
	for (const u16 word : std::array<u16, 2>{0x4000, 0x8000})
	{
		take.slots[0].words = {word};
		store.autosave(full_profile(), take, "x");
		store.files.wait_idle();
	}
	check(store.sets.submit(store.files, dir.path, 1, {take, {}}, "2000-01-02T03:04:05Z"));
	const auto set = store.sets.poll();
	check(set.size() == 1 && !set[0].saved, "saving a set over the damaged one reports that it failed");
	for (const auto& file : files)
		check(pbd::json::read_text(file).value == damaged, "the damaged file is as it was");
	check(store.library.at(3) == take, "the new take is still there while Practice runs");

	store.autosave(full_profile(), empty_recordings(12), "x");
	store.files.wait_idle();
	check(load_recordings(root, 12).state == load_state::loaded, "another dummy's recordings are saved");
}

PBD_TEST(PbdPracticeStore, AutosaveRetriesFailedSettingsAndThePreviousDummy)
{
	const pbd::test::temporary_directory dir;
	std::map<std::filesystem::path, unsigned> attempts;
	memory store([&](const std::filesystem::path& file, const std::string& text)
		{
			return ++attempts[file] > 1 && commit_text(file, text);
		});
	store.root = dir.path;
	store.library[12] = empty_recordings(12);
	const auto settings = full_profile();
	auto take = empty_recordings(3);
	take.slots[0].words = {0, 0x4000, 0x4040, 0};
	store.autosave(settings, take, "x");
	store.files.wait_idle();
	check(load_profile(dir.path).state == load_state::absent && load_recordings(dir.path, 3).state == load_state::absent,
		"the first commits fail");
	check(store.saved == settings && store.library.at(3) == take, "failed writes retain the live settings and take");
	store.autosave(settings, store.library.at(12), "y");
	store.files.wait_idle();
	check(attempts.at(profile_path(dir.path)) == 2 && attempts.at(recordings_path(dir.path, 3)) == 2,
		"unchanged settings and the previous dummy retry on the next save check");
	const auto reopened = load_profile(dir.path);
	const auto recordings = load_recordings(dir.path, 3);
	check(reopened.state == load_state::loaded && reopened.value == settings &&
			  recordings.state == load_state::loaded && recordings.value == take,
		"reopening restores both successful retries");
}

PBD_TEST(PbdPracticeStore, TheMoveHeartbeatDoesNotFlushPlayerSaves)
{
	using namespace pbd::practice_store;
	unsigned saves = 0, messages = 0;
	writer files([&](const std::filesystem::path&, const std::string&)
		{
			++saves;
			return true;
		});
	const auto text = []
	{
		return "current";
	};
	check(files.submit("status.json", text, [&](const std::filesystem::path&, const std::string&)
				   {
					   ++messages;
					   return true;
				   })
			.get());
	check(files.submit("profile.json", text).get());
	check(saves == 1 && messages == 1);
}

PBD_TEST(PbdPracticeStore, NativeOptionsNeverCommitUnsetAttackData)
{
	for (const unsigned attack : {0u, 1u, 2u})
	{
		std::array<std::uint32_t, 7> options{2, 1, 0, attack, 0, 19, 21};
		auto expected = options;
		expected[3] = attack ? attack : 1;
		pbd::practice::prepare_game_options(options);
		check(options == expected);
	}
}

PBD_TEST(PbdPracticeStore, EmptyingOnlyTheSelectedSlotDisablesTheReaction)
{
	using namespace pbd::practice;
	contact_reaction choice{after_contact::action, 3};
	choice.slot_emptied(2);
	check(choice.kind == after_contact::action && choice.slot == 3);
	choice.slot_emptied(3);
	check(choice == contact_reaction{});
	choice = {after_contact::movement};
	choice.slot_emptied(0);
	check(choice.kind == after_contact::movement);
}

PBD_TEST(PbdPracticeStore, WriterKeepsTheLatestText)
{
	std::latch started{1}, release{1};
	std::vector<std::string> committed;
	{
		writer files([&](const std::filesystem::path&, const std::string& text)
			{
				committed.push_back(text);
				return text != "fail";
			});
		pbd::test::release_on_exit unblock([&]
			{
				release.count_down();
			});
		// The writer owns the first job here, before either the text or its commit can fail to allocate.
		auto initial = files.submit("profile.json", [&]
			{
				started.count_down();
				release.wait();
				return std::string("first");
			});
		started.wait();
		// While the first write runs, three more texts for one file leave only the newest.
		std::vector<std::future<bool>> updates;
		for (const auto* text : {"second", "third", "fourth"})
			updates.push_back(files.submit("profile.json", [text]
				{
					return std::string(text);
				}));
		auto failed = files.submit("other.json", []
			{
				return std::string("fail");
			});
		unblock.finish();
		files.wait_idle();
		check(initial.get() && !updates[0].get() && !updates[1].get() && updates[2].get() && !failed.get(),
			"only committed texts succeed; superseded texts and failed commits report failure");
	}
	check(committed.size() == 3 && committed[0] == "first");
	check(std::count(committed.begin(), committed.end(), "fourth") == 1 && std::count(committed.begin(), committed.end(), "second") == 0);
	// The real commit, and the writer's destructor finishing what is pending.
	const pbd::test::temporary_directory dir;
	{
		writer files;
		files.submit(profile_path(dir.path), []
			{
				return serialize(full_profile(), "x");
			});
	}
	check(load_profile(dir.path).value == full_profile());
}

// Every dummy's saved slots are read at the start.
PBD_TEST(PbdPracticeStore, EveryDummysRecordingsAreReadAtTheStart)
{
	const pbd::test::temporary_directory dir;
	check(commit_text(recordings_path(dir.path, 3), serialize(empty_recordings(3), "x")));
	auto twelve = empty_recordings(12);
	twelve.slots[1].words = {0x4000, 0x4000};
	check(commit_text(recordings_path(dir.path, 12), serialize(twelve, "x")));
	check(commit_text(recordings_path(dir.path, 7), serialize(empty_recordings(8), "x")));
	std::filesystem::create_directories(dir.path / "recordings" / "abc");
	std::filesystem::create_directories(dir.path / "recordings" / "035");
	std::filesystem::create_directories(dir.path / "recordings" / u8"練習");
	const auto found = load_library(dir.path);
	check(found.dummies.size() == 2 && found.dummies.at(12) == twelve && found.dummies.at(3) == empty_recordings(3));
	check(found.refused.size() == 1 && found.refused[0].name == "recordings/7/autosave.json" &&
		  found.refused[0].error == "bad_character" && found.refused[0].set_aside);
	check(load_library(dir.path / "missing").dummies.empty());
}

PBD_TEST(PbdPracticeStore, RecordingsAreFoundWhenTheirFolderCannotBeListed)
{
	const pbd::test::temporary_directory dir;
	auto saved = empty_recordings(3);
	saved.slots[0].words = {0x4000};
	check(commit_text(recordings_path(dir.path, 3), serialize(saved, "x")));
	// The folder refuses a listing, while the files inside it can still be opened by name.
	const auto folder = dir.path / "recordings";
#if defined(_WIN32)
	const auto icacls = [&](const std::string& change)
	{
		return std::system(("icacls \"" + folder.string() + "\" " + change + " >nul").c_str()) == 0;
	};
	check(icacls("/deny *S-1-1-0:(RD)"));
#else
	using std::filesystem::perms;
	std::filesystem::permissions(folder, perms::owner_read, std::filesystem::perm_options::remove);
#endif
	std::error_code listing;
	std::filesystem::directory_iterator(folder, listing);
	const bool readable = std::ifstream(recordings_path(dir.path, 3), std::ios::binary).good();
	const auto found = load_library(dir.path);
#if defined(_WIN32)
	check(icacls("/remove:d *S-1-1-0"));
#else
	std::filesystem::permissions(folder, perms::owner_read, std::filesystem::perm_options::add);
#endif
#ifdef GTEST_SKIP
	if (!listing)
		GTEST_SKIP() << "This account can still list the recordings folder";
#endif
	check(listing == std::errc::permission_denied && readable, "the folder must deny listing and allow reading a known file");
	check(found.dummies.contains(3) && found.dummies.at(3) == saved);
}

namespace
{
	using pbd::json::json_value;
	json_value json_input(std::string_view source)
	{
		auto parsed = pbd::json::json_parser(source).parse();
		check(parsed.value);
		return std::move(*parsed.value);
	}
	profile profile_field(std::string field, json_value value)
	{
		auto parsed = parse_profile(pbd::json::serialize(
			json_value::object({{"schema", json_value::string(std::string(profile_schema))}, {std::move(field), std::move(value)}})));
		check(parsed.value, parsed.error);
		return std::move(*parsed.value);
	}
	void replace_field(json_value& object, std::string name, json_value value)
	{
		for (auto& [key, item] : object.fields)
		{
			if (key == name)
			{
				item = std::move(value);
				return;
			}
		}
		object.fields.emplace_back(std::move(name), std::move(value));
	}
	std::array<bool, 7> display_flags(const pbd::practice::display_settings& value)
	{
		return {value.p1_history, value.p2_history, value.attack_info,
			value.frame_data, value.control_hints, value.movement_streaks, value.training_overlay};
	}
	recordings recording_fields(json_value playback, json_value slots)
	{
		auto parsed = parse_recordings(
			pbd::json::serialize(json_value::object({{"schema", json_value::string(std::string(recordings_schema))},
				{"character", detail::code(13)}, {"playback", std::move(playback)}, {"slots", std::move(slots)}})),
			13);
		check(parsed.value, parsed.error);
		return std::move(*parsed.value);
	}
	slot slot_field(std::string field, json_value value)
	{
		auto item = slot_json(empty_recordings(13).slots[0]);
		replace_field(item, "words", json_value::string(encode_words({0, 0x8040, 0x4000, 0})));
		replace_field(item, std::move(field), std::move(value));
		return recording_fields(json_value::object(), json_value::array({std::move(item)})).slots[0];
	}
} // namespace

PBD_TEST(PbdPracticeStore, EveryDisplayFlagAcceptsOnlyBooleans)
{
	constexpr std::array names{"p1History", "p2History", "attackInfo", "frameData", "controlHints", "movementStreaks", "trainingOverlay"};
	for (std::size_t i = 0; i < names.size(); ++i)
	{
		const auto disabled = display_flags(profile_field("display", json_value::object({{names[i], json_value::boolean(false)}})).displays);
		for (std::size_t bit = 0; bit < disabled.size(); ++bit)
			check(disabled[bit] == (bit != i));
		for (const auto invalid : {"null", "0", "1", "\"false\"", "[]", "{}"})
		{
			const auto read = profile_field("display", json_value::object({{names[i], json_input(invalid)}}));
			check(read.displays == pbd::practice::display_settings{});
		}
	}
	for (const auto invalid : {"null", "0", "false", "[]", "\"display\""})
		check(profile_field("display", json_input(invalid)).displays == pbd::practice::display_settings{}, invalid);
}

PBD_TEST(PbdPracticeStore, EveryDummyRowClampsOrDefaultsInvalidValues)
{
	struct row
	{
		const char* group;
		const char* name;
		u32 low, high, fallback;
		u32 (*read)(const dummy_rows&);
	};
	const std::array<row, 11> rows{{
		{"offense", "movement", 0, pbd::practice::movement::preset_count - 1, 0,
			[](const dummy_rows& v)
			{
				return static_cast<u32>(v.offense.movement);
			}},
		{"offense", "wavedashSpeed", 2, 8, 3, [](const dummy_rows& v)
			{
				return v.offense.wavedash_speed;
			}},
		{"offense", "reactionKind", 0, 3, 0, [](const dummy_rows& v)
			{
				return static_cast<u32>(v.offense.reaction.kind);
			}},
		{"offense", "reactionInput", 0, 8, 0, [](const dummy_rows& v)
			{
				return static_cast<u32>(v.offense.reaction.input);
			}},
		{"offense", "reactionSlot", 0, 7, 0, [](const dummy_rows& v)
			{
				return v.offense.reaction.slot;
			}},
		{"offense", "counted", 0, 2, 2, [](const dummy_rows& v)
			{
				return static_cast<u32>(v.offense.counted);
			}},
		{"offense", "times", 1, 5, 1, [](const dummy_rows& v)
			{
				return v.offense.times;
			}},
		{"defense", "movement", 0, pbd::practice::movement::preset_count - 1, 0, [](const dummy_rows& v)
			{
				return static_cast<u32>(v.defense.movement);
			}},
		{"defense", "wavedashSpeed", 2, 8, 3, [](const dummy_rows& v)
			{
				return v.defense.wavedash_speed;
			}},
		{"defense", "wavedashEnd", 0, 2, 0, [](const dummy_rows& v)
			{
				return static_cast<u32>(v.defense.wavedash_end);
			}},
		{"defense", "dashEnd", 0, 1, 0, [](const dummy_rows& v)
			{
				return static_cast<u32>(v.defense.dash_end);
			}},
	}};
	for (const auto& rule : rows)
	{
		const auto read = [&](json_value value)
		{
			const auto profile = profile_field("dummies",
				json_value::object({{"13", json_value::object({{rule.group, json_value::object({{rule.name, std::move(value)}})}})}}));
			return rule.read(profile.dummies.at(13));
		};
		check(read(detail::code(0)) == rule.low);
		check(read(detail::code(rule.high + 1)) == rule.high);
		check(read(json_input("9007199254740991")) == rule.high);
		for (const auto invalid : {"-1", "null", "false", "[]", "{}", "\"3\"", "1.5", "1e3", "9007199254740992"})
			check(read(json_input(invalid)) == rule.fallback, invalid);
	}
}

PBD_TEST(PbdPracticeStore, AllGameOptionsNeedNumbersAndStayInMenuRanges)
{
	for (std::size_t i = 0; i < game_option_names.size(); ++i)
	{
		for (const auto invalid : {"null", "false", "[]", "{}", "\"1\""})
		{
			auto options = json_value::object();
			for (const auto name : game_option_names)
				detail::put(options, std::string(name), detail::code(0));
			replace_field(options, std::string(game_option_names[i]), json_input(invalid));
			check(!profile_field("gameOptions", options).options);
		}
		for (const auto number : {"-1", "1.5", "1e3", "9007199254740992"})
		{
			auto options = json_value::object();
			for (const auto name : game_option_names)
				detail::put(options, std::string(name), detail::code(0));
			replace_field(options, std::string(game_option_names[i]), json_input(number));
			check(profile_field("gameOptions", options).options == game_options{0, 0, 0, 1, 0});
		}
		auto options = json_value::object();
		for (const auto name : game_option_names)
			detail::put(options, std::string(name), detail::code(0));
		replace_field(options, std::string(game_option_names[i]), json_input("9007199254740991"));
		auto expected = game_options{0, 0, 0, 1, 0};
		expected[i] = pbd::practice::game_option_maximum[i];
		check(profile_field("gameOptions", options).options == expected);
	}
}

PBD_TEST(PbdPracticeStore, SlotFlagsCountsNamesAndPlaybackStaySafe)
{
	check(!slot_field("trim", json_value::boolean(false)).trim);
	for (const auto invalid : {"null", "0", "1", "\"false\"", "[]", "{}"})
		check(slot_field("trim", json_input(invalid)).trim, invalid);
	for (const auto name : {"leadingNeutral", "trailingNeutral", "stopChord", "frequency"})
	{
		for (const auto invalid : {"null", "-1", "false", "[]", "{}", "\"3\"", "1.5", "1e3", "9007199254740992"})
		{
			const auto read = slot_field(name, json_input(invalid));
			check(read.leading_neutral == 0 && read.trailing_neutral == 0 && read.stop_chord == 0);
			check(read.frequency == 1);
		}
		const auto high = slot_field(name, json_input("9007199254740991"));
		check(high.stop_chord + high.leading_neutral + high.trailing_neutral <= high.words.size());
		check(high.frequency <= 10);
	}
	for (const auto invalid : {"null", "0", "false", "[]", "{}", "\"\"", "\"bad\\nname\"", "\"bad\\u007fname\""})
		check(slot_field("name", json_input(invalid)).name == "Slot 1", invalid);
	check(slot_field("name", json_value::string(std::string(33, 'a'))).name == "Slot 1");
	check(slot_field("name", json_value::string(std::string(32, 'a'))).name == std::string(32, 'a'));
	for (const auto invalid : {"null", "0", "false", "[]", "{}", "\"A\"", "\"AA\"", "\"AAB\"", "\"AAA=\""})
		check(slot_field("words", json_input(invalid)).words.empty(), invalid);
	for (const auto invalid : {"null", "-1", "false", "[]", "{}", "\"3\"", "1.5", "1e3", "9007199254740992"})
		check(recording_fields(json_value::object({{"interval", json_input(invalid)}}), json_value::array()).interval == default_interval, invalid);
	check(recording_fields(json_value::object({{"interval", json_input("9007199254740991")}}), json_value::array()).interval == 3);
}

PBD_TEST(PbdPracticeStore, DocumentBudgetsDuplicateKeysAndUtf8AreEnforced)
{
	const auto profile = serialize(full_profile(), "x");
	const auto recording = serialize(empty_recordings(13), "x");
	const auto refused = [](const std::string& text, bool slots)
	{
		check(slots ? !parse_recordings(text, 13).value : !parse_profile(text).value);
	};
	for (const auto slots : {false, true})
	{
		const auto& valid = slots ? recording : profile;
		const auto closing = valid.find_last_of('}');
		const unsigned cuts = slots ? 64 : 256;
		for (unsigned cut = 0; cut <= cuts; ++cut)
			refused(valid.substr(0, closing * cut / cuts), slots);
		refused(valid + std::string(pbd::json::max_file_bytes, ' '), slots);
		refused(changed(valid, "\"schema\":", "\"schema\":null,\"schema\":"), slots);
		refused(
			changed(valid, "\"savedAt\":\"x\"", "\"savedAt\":\"x\",\"note\":\"" + std::string(1, static_cast<char>(0xff)) + "\""), slots);
		refused(
			changed(valid, "\"savedAt\":\"x\"", "\"savedAt\":\"x\",\"note\":\"" + std::string(max_string_bytes + 1, 'a') + "\""), slots);
		refused(std::string("\xEF\xBB\xBF") + valid, slots);
		refused(valid + "{}", slots);
	}
	refused(changed(profile, "\"times\":3", "\"times\":3,\"times\":1"), false);
	refused(R"({"schema":"pbd-practice-profile-1","trainingMode":"defense","training\u004dode":"offense"})", false);
	refused(changed(recording, "\"frequency\":1", "\"frequency\":1,\"frequency\":2"), true);
}

PBD_TEST(PbdPracticeStore, RestartSettingsAndInputDelayAreRemembered)
{
	using namespace pbd::practice_store;
	profile value;
	value.dummy_back = true;
	value.switch_positions = true;
	value.input_delay = 4;
	const auto text = serialize(value, "x");
	const auto parsed = parse_profile(text);
	check(parsed.value && *parsed.value == value, "they come back next launch");
	const auto older = parse_profile(R"({"schema":"pbd-practice-profile-1","restartPosition":"left_wall"})");
	check(older.value && !older.value->dummy_back && !older.value->switch_positions && older.value->input_delay == 0 &&
			  older.value->restart == restart_position::left_wall,
		"a profile from before them keeps Front, Don't Switch Position and Not Set");
	const auto field = [](std::string_view name, std::string_view json)
	{
		const auto read = parse_profile(R"({"schema":"pbd-practice-profile-1",")" + std::string(name) + "\":" + std::string(json) + "}");
		check(read.value.has_value(), "the profile reads");
		return *read.value;
	};
	for (const auto invalid : {"\"BACK\"", "\"left\"", "1", "true", "null"})
		check(!field("dummyDirection", invalid).dummy_back, "only \"back\" turns the dummy");
	for (const auto invalid : {"1", "\"true\"", "null", "[]"})
		check(!field("switchPositions", invalid).switch_positions, "only true switches positions");
	check(field("inputDelay", "6").input_delay == 6 && field("inputDelay", "99").input_delay == pbd::practice::max_input_delay,
		"a delay above the menu's last choice is its last choice");
	for (const auto invalid : {"-1", "\"3\"", "null", "2.5"})
		check(field("inputDelay", invalid).input_delay == 0, "anything but a whole number of frames is Not Set");
}
