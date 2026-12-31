// Corrections from the late word to the boundary that ends them, through the session's own callbacks (stand_in_fight.h). A
// fight whose words come late must play each tick again as often as its corrections say, publish the same rows as the same
// fight with every word in time, each once, and leave the same memory.
#include "stand_in_fight.h"
#include "Emu/PBD/core/session/pbd_diagnostic_file.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <algorithm>
#include <bit>
#include <string>

using namespace pbd;
using pbd::session_runtime::trace_snapshot;
using pbd::test::check;
using pbd::test::same_row;
using pbd::test::stand_in_fight;

namespace
{
	constexpr u32 fight_ticks = 40, last_tick = 50, extent = 64;
	constexpr u32 last_predicted = fight_ticks + stand_in_fight::predicted_after_fight;

	// One battle update. A fighter's state grows from both fighters' states, its buttons, the game's random numbers, the time
	// and a register that the frame loop carries, so a wrong word in one tick changes every tick after it. The effect goes to
	// a page that the state picks: a wrong tick writes pages that the right one leaves alone.
	void update_battle(stand_in_fight& fight, const std::array<u32, 2>& held, const std::array<u32, 2>& pressed)
	{
		const auto fighter = game_address::actor;
		auto& carried = fight.thread().gpr[14];
		const u32 random = fight.load<u32>(fight.random_seed) * 1103515245 + 12345 + (pressed[0] | pressed[1]);
		fight.store(fight.random_seed, random);
		std::array<u32, 2> next{};
		for (u32 side = 0; side < 2; ++side)
			next[side] = std::rotl(fight.load<u32>(fighter(side)) ^ held[side], 7) * 0x01000193 + fight.load<u32>(fighter(1 - side)) + pressed[side] +
			             random + static_cast<u32>(carried) + static_cast<u32>(fight.time());
		for (u32 side = 0; side < 2; ++side)
			fight.store(fighter(side), next[side]);
		carried = std::rotl(static_cast<u32>(carried), 9) ^ next[0] ^ next[1];
		fight.store(fight.own_block + next[0] % 16 * 0x1000 + next[1] % 0x400 * 4, next[1]);
	}

	// Each port's words. They change at every tick, so that a word that is predicted is wrong.
	std::array<std::vector<u16>, 2> changing_words()
	{
		constexpr std::array<u16, 8> buttons{pad_bits::left, pad_bits::square, pad_bits::down, pad_bits::down | pad_bits::right, pad_bits::triangle,
			pad_bits::right | pad_bits::cross, pad_bits::circle, 0};
		std::array<std::vector<u16>, 2> words;
		for (u32 t = 0; t < extent; ++t)
		{
			words[0].push_back(buttons[t % buttons.size()]);
			words[1].push_back(buttons[(t * 3 + 1) % buttons.size()]);
		}
		return words;
	}

	struct correction
	{
		u32 boundary = 0, first = 0; // where it is found, and the tick it goes back to
	};

	struct late_words
	{
		const char* name;
		std::vector<stand_in_fight::arrival> late;
		std::vector<correction> corrections;
		std::vector<u32> unchanged{}; // ticks whose word is the one before
	};

	struct outcome
	{
		std::vector<stand_in_fight::played_tick> played;
		std::vector<trace_snapshot> rows;
		std::vector<u8> memory;
		u64 carried = 0;
		u32 corrections = 0;
		s32 compared_through = -1;
		u32 missing_reports = 0;
	};

	// The fight on the PC of port `role`. `reported`: the other PC's rows, whose state it tells this one.
	outcome play(u32 role, std::array<std::vector<u16>, 2> words, const std::vector<stand_in_fight::arrival>& late = {},
		const std::vector<trace_snapshot>* reported = nullptr, std::function<bool(const trace_snapshot&)> write_trace = {},
		std::optional<stand_in_fight::pad_write> reader = {})
	{
		stand_in_fight::setup setup{.role = role, .fight_ticks = fight_ticks, .words = std::move(words), .reported = reported, .write_trace = std::move(write_trace)};
		for (u32 t = 0; t < extent; ++t)
		{
			const auto found = std::find_if(late.begin(), late.end(), [&](const auto& word)
				{
					return word.tick == t;
				});
			setup.arrivals.push_back(found != late.end() ? *found : stand_in_fight::arrival{t, t < setup.delay ? 0 : t - setup.delay});
		}
		setup.reader = reader;
		stand_in_fight fight(std::move(setup));
		fight.play(last_tick, [&](const auto& held, const auto& pressed)
			{
				if (reader && fight.tick() >= reader->tick)
					check(fight.load<u32>(reader->address) == reader->value, "a correction rewound the pad reader");
				update_battle(fight, held, pressed);
			});
		const auto& peer = fight.session.match().peer;
		return {std::move(fight.played), std::move(fight.published), fight.memory(), fight.thread().gpr[14], peer.prediction.corrections,
			peer.confirmation.hash_checked, peer.confirmation.session_states.missing + peer.confirmation.segment_states.missing};
	}

	std::vector<stand_in_fight::played_tick> expected_ticks(const std::vector<correction>& corrections)
	{
		std::vector<stand_in_fight::played_tick> ticks;
		for (u32 t = 0; t <= last_tick; ++t)
		{
			for (const auto& [boundary, first] : corrections)
				for (u32 again = first; boundary == t && again < boundary; ++again)
					ticks.push_back({again, true});
			ticks.push_back({t, false});
		}
		return ticks;
	}
} // namespace

PBD_TEST(PbdCorrectionRun, LateWordsEndWhereTheRightOnesDo)
{
	constexpr u32 deepest = stand_in_fight::max_prediction, first_row = stand_in_fight::first_predicted;
	const std::vector<late_words> cases{
		{"one tick", {{20, 21}}, {{21, 20}}},
		{"the deepest correction", {{20, 20 + deepest}}, {{20 + deepest, 20}}},
		{"the first tick that predicts", {{first_row, first_row + deepest}}, {{first_row + deepest, first_row}}},
		{"the last tick that predicts", {{last_predicted, last_predicted + 1}}, {{last_predicted + 1, last_predicted}}},
		{"across the end of the round", {{fight_ticks - 2, last_predicted + 1}}, {{last_predicted + 1, fight_ticks - 2}}},
		{"the next tick's word still missing", {{20, 24}, {21, 27}}, {{24, 20}, {27, 21}}},
		{"a later word first", {{20, 28}, {21, 25}}, {{25, 21}, {28, 20}}},
		{"a word after the first wrong tick during the correction", {{20, 26}, {23, 26, true}}, {{26, 20}, {26, 23}}},
		{"a word before the first wrong tick during the correction", {{20, 26, true}, {21, 26}}, {{26, 21}, {26, 20}}},
		{"right predictions", {{20, 26}, {21, 26}}, {}, {20, 21}},
		{"right predictions, then a wrong one", {{20, 26}, {21, 26}, {22, 26}}, {{26, 22}}, {20, 21}},
	};
	for (const late_words& c : cases)
	{
		auto words = changing_words();
		for (const u32 t : c.unchanged)
			for (auto& port : words)
				port[t] = port[t - 1];
		const outcome in_time = play(0, words);
		check(!in_time.corrections && in_time.played == expected_ticks({}) && in_time.rows.size() == last_tick, "the fight whose words came in time");
		for (u32 role = 0; role < 2; ++role)
		{
			const std::string where = std::string(c.name) + ", port " + std::to_string(role) + ": ";
			const outcome late = play(role, words, c.late, &in_time.rows);
			check(late.corrections == c.corrections.size(), where + "the number of corrections");
			check(late.played == expected_ticks(c.corrections), where + "the game did not run the ticks of the correction again, each once and in order");
			check(std::equal(late.rows.begin(), late.rows.end(), in_time.rows.begin(), in_time.rows.end(), same_row),
				where + "a published row is not the one that the right words give");
			check(late.memory == in_time.memory && late.carried == in_time.carried, where + "the game is not where the right words lead");
			check(late.compared_through == static_cast<s32>(last_tick) - 1 && !late.missing_reports,
				where + "a confirmed tick was not compared with the other PC's");
		}
	}
}

PBD_TEST(PbdCorrectionRun, BothOrdersOnThePadPageMatchTheOnTimeFight)
{
	const auto words = changing_words();
	for (const bool first : {true, false})
	{
		const stand_in_fight::pad_write reader{20, 0x12345678, first};
		const auto in_time = play(0, words, {}, nullptr, {}, reader);
		check(!in_time.corrections && in_time.rows.size() == last_tick);
		for (const u32 role : {0u, 1u})
		{
			const auto late = play(role, words, {{20, 24}}, &in_time.rows, {}, reader);
			check(late.corrections == 1 && late.played == expected_ticks({{24, 20}}));
			check(std::equal(late.rows.begin(), late.rows.end(), in_time.rows.begin(), in_time.rows.end(), same_row));
			check(late.memory == in_time.memory && late.carried == in_time.carried);
		}
	}
}

// What the late-word tests rely on: the game shows a wrong word to the end.
PBD_TEST(PbdCorrectionRun, OneWrongWordStaysInTheGame)
{
	const auto words = changing_words();
	const outcome right = play(0, words);
	for (const u32 port : {0u, 1u})
	{
		auto changed = words;
		changed[port][20] ^= pad_bits::circle;
		const outcome wrong = play(0, changed);
		check(wrong.memory != right.memory && wrong.carried != right.carried);
		for (u32 t = 0; t < last_tick; ++t)
			check((wrong.rows[t].tick.combat == right.rows[t].tick.combat) == (t <= 20), "the state after the wrong word");
	}
}

PBD_TEST(PbdCorrectionRun, AShortDiagnosticWriteLeavesConfirmedRowsAndGameMemoryIntact)
{
	struct disk
	{
		unsigned writes = 0;
		bool open(const std::string&, bool) { return true; }
		void close() {}
		std::uint64_t seek(std::uint64_t)
		{
			return ~std::uint64_t{0};
		}
		bool truncate()
		{
			return false;
		}
		std::size_t write(const void*, std::size_t size) { return ++writes == 4 ? size - 1 : size; }
	};
	const auto words = changing_words();
	const std::vector<stand_in_fight::arrival> late{{20, 24}};
	const auto expected = play(0, words, late);
	pbd::diagnostics::bounded_file<disk> output;
	check(output.open("short/update-inputs.jsonl"));
	unsigned calls = 0;
	const auto actual = play(0, words, late, nullptr, [&](const trace_snapshot& row)
		{
			++calls;
			return output.write(&row.index, sizeof(row.index)) == sizeof(row.index);
		});
	check(calls == 4 && output.stopped());
	check(actual.played == expected.played && actual.corrections == 1);
	check(actual.rows.size() == last_tick && std::equal(actual.rows.begin(), actual.rows.end(), expected.rows.begin(), expected.rows.end(), same_row));
	check(actual.memory == expected.memory && actual.carried == expected.carried);
}
