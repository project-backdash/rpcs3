#include "lobby_set_driver_model.h"

#include "Emu/PBD/emulator/match/pbd_rank_screens.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using pbd::test::check;
using namespace lobby_test_state;

namespace
{
	using stake_event = pbd::rank_stakes::event;
	using pbd::rank_stakes::game_values;
	// Left (rank 11) ranks up to 12 with a set win; right (rank 10) has nothing at stake.
	const pbd::rank_stakes::stakes climbing{{{stake_event::promote, stake_event::none, 12, 11}, {stake_event::none, stake_event::none, 10, 10}}};
	game_values values(std::array<std::uint32_t, 2> stake, std::array<int, 2> promote)
	{
		game_values out;
		out.stake = stake;
		out.promote = promote;
		return out;
	}
} // namespace

// The stock Ranked screens: each game's stake words and rank-up ranks follow the score, as the VS cards' tags do.
PBD_TEST(PbdLobbySetDriver, RankScreenValuesFollowTheScore)
{
	using namespace pbd::rank_stakes;
	// First to 2: nothing at 0-0; at 1-0 the left player's win ends the set; at 0-1 neither left outcome can; at 1-1 both.
	check(plan(climbing, {0, 0}, 2) == game_values{});
	check(plan(climbing, {1, 0}, 2) == values({1, 0}, {12, -1}));
	check(plan(climbing, {0, 1}, 2) == game_values{});
	check(plan(climbing, {1, 1}, 2) == values({1, 0}, {12, -1}));
	// A demotion risk is 2; a side with both shows its promotion chance (1), since the game draws nothing for its "both".
	const stakes swinging{{{stake_event::promote, stake_event::demote, 12, 10}, {stake_event::none, stake_event::demote, 10, 9}}};
	check(plan(swinging, {1, 1}, 2) == values({1, 2}, {12, -1}));
	check(plan(swinging, {0, 1}, 2) == values({2, 0}, {-1, -1}) && plan(swinging, {1, 0}, 2) == values({1, 2}, {12, -1}));
	// A placing set shows the rank-up screen only above rank 0, and never a stake; a demoting loss never shows it.
	const stakes placing{{{stake_event::place, stake_event::place, 3, 0}, {stake_event::place, stake_event::place, 0, 0}}};
	check(plan(placing, {1, 1}, 2) == values({0, 0}, {3, -1}));
	// The stake writes go to both sides' stake words after the battle's own setup, or nowhere when nothing is at stake.
	const auto stakes_written = stake_writes(values({1, 2}, {-1, -1}));
	check(stakes_written.count == 2 && stakes_written.writes[0] == guest_write{0x106c9d2c, 4, 1} &&
		  stakes_written.writes[1] == guest_write{0x106c9d68, 4, 2});
	check(!stake_writes(game_values{}).count && !stake_writes(values({0, 0}, {12, -1})).count);
	// Watchers write the values the players recorded: the start's form reads back exactly, and only that form.
	const auto recorded = values({1, 2}, {12, -1});
	const auto form = values_json(recorded);
	check(read_values(&form) == recorded &&
		  pbd::json::serialize(form) == R"({"stakeLeft":1,"stakeRight":2,"promoteLeft":12,"promoteRight":-1})");
	const auto reread = pbd::json::json_parser(pbd::json::serialize(form)).parse();
	check(reread.value && read_values(&*reread.value) == recorded);
	for (const auto bad : {R"({"stakeLeft":3,"stakeRight":0,"promoteLeft":-1,"promoteRight":-1})",
			 R"({"stakeLeft":0,"stakeRight":0,"promoteLeft":35,"promoteRight":-1})", R"({"stakeLeft":0,"stakeRight":0,"promoteLeft":-2,"promoteRight":-1})",
			 R"({"stakeLeft":0,"stakeRight":0,"promoteLeft":-1})", R"({"stakeLeft":0,"promoteLeft":-1,"promoteRight":-1})", R"([1,2])"})
	{
		const auto parsed = pbd::json::json_parser(bad).parse();
		check(parsed.value && !read_values(&*parsed.value));
	}
	// The values are taken between games and kept from the VS screen through the fight.
	for (const std::uint32_t scene : {8u, 12u, 16u, 17u})
		check(!values_may_change(scene));
	for (const std::uint32_t scene : {0u, 1u, 2u, 3u, 9u})
		check(values_may_change(scene));
}

// The rank-up screen: only when this game's winner is promoted by it, and then the winner's rank byte and change word.
PBD_TEST(PbdLobbySetDriver, RankScreensPromoteOnlyOnTheDecidingGame)
{
	using namespace pbd::rank_stakes;
	const std::array<std::uint32_t, 2> held{11, 10};
	const auto deciding = plan(climbing, {1, 1}, 2);
	// The left player wins the deciding game: rank 12 and change 1 on the left, the right's byte written back as held.
	const auto left_won = promotion_writes(deciding, winner_side({1, 0, 1}), held);
	check(left_won.count == 3 && left_won.writes[0] == guest_write{0x106c9a50, 1, 12} && left_won.writes[1] == guest_write{0x106c9c44, 1, 10} &&
		  left_won.writes[2] == guest_write{0x106c9d30, 4, 1});
	// The right player wins it: no promotion, both bytes as held, no change word.
	const auto right_won = promotion_writes(deciding, winner_side({2, 1, 0}), held);
	check(right_won.count == 2 && right_won.writes[0] == guest_write{0x106c9a50, 1, 11} && right_won.writes[1] == guest_write{0x106c9c44, 1, 10});
	// A draw names no winner: both bytes as held; it is played again at the same score.
	check(!winner_side({0, 0, 0}) && !winner_side({1, 1, 0}) && promotion_writes(deciding, winner_side({0, 0, 0}), held).count == 2);
	// A game that cannot end the set with a promotion writes nothing at its end.
	for (const pbd::rank_stakes::score games : {pbd::rank_stakes::score{0, 0}, pbd::rank_stakes::score{0, 1}})
		check(!promotion_writes(plan(climbing, games, 2), 0u, held).count);

	// The records keep the promoted rank once the game took it: change word 1 and the promoted rank in the byte.
	check(kept_promotion(deciding, 0, 1, 12) == 12u);
	check(!kept_promotion(deciding, 0, 0, 12) && !kept_promotion(deciding, 0, 1, 11) && !kept_promotion(deciding, 1, 1, 12) &&
		  !kept_promotion(deciding, 0, 3, 12) && !kept_promotion(game_values{}, 0, 1, 0));

	// Whatever the stakes, score and winner, the writes touch only the stake and change words and the rank bytes: never the
	// game's record of the last winner, which the next game's random draws depend on, nor the bonus marker.
	const std::array<std::uint32_t, 6> allowed{0x106c9d2c, 0x106c9d68, 0x106c9d30, 0x106c9d6c, 0x106c9a50, 0x106c9c44};
	const std::array<stake_event, 4> events{stake_event::none, stake_event::promote, stake_event::demote, stake_event::place};
	std::uint32_t plans = 0;
	for (const auto win : events)
		for (const auto loss : events)
			for (const std::uint32_t first_to : {1u, 2u, 3u})
				for (std::uint32_t left = 0; left < first_to; ++left)
					for (std::uint32_t right = 0; right < first_to; ++right)
					{
						const stakes set{{{win, loss, 12, 9}, {loss == stake_event::place ? stake_event::place : win, loss, 0, 34}}};
						const auto game = plan(set, {left, right}, first_to);
						for (const auto winner : {std::optional<std::uint32_t>{0}, std::optional<std::uint32_t>{1}, std::optional<std::uint32_t>{}})
							for (const auto& written : {stake_writes(game), promotion_writes(game, winner, held)})
								for (std::uint32_t i = 0; i < written.count; ++i)
								{
									const auto at = written.writes[i].address;
									check(std::find(allowed.begin(), allowed.end(), at) != allowed.end());
									++plans;
								}
					}
	check(plans > 0);
}

// The end-of-match probe runs on every frame of phase 8 at every round end; its writes are logged once per match end.
PBD_TEST(PbdLobbySetDriver, RankScreensLogOnceAtEachMatchEnd)
{
	pbd::rank_screens::end_log log;
	const auto lines = [&](std::optional<std::uint32_t> winner, bool written, std::uint32_t frames)
	{
		std::uint32_t out = 0;
		for (std::uint32_t frame = 0; frame < frames; ++frame)
			out += log.due(winner, written) ? 1u : 0u;
		return out;
	};
	// A deciding game won 3-0: two round ends name no winner, the last names the left side.
	check(lines(std::nullopt, true, 119) == 0 && lines(std::nullopt, true, 119) == 0);
	check(lines(0u, true, 119) == 1);
	// A rollback re-executes the end: frames before the winner was named, the same winner, then a corrected one and back.
	check(lines(std::nullopt, true, 3) == 0 && lines(0u, true, 3) == 0);
	check(lines(1u, true, 5) == 1 && lines(0u, true, 5) == 1);
	// A failing write is named once, and so is the recovery after it.
	check(lines(0u, false, 50) == 1 && lines(0u, true, 50) == 1);
	check(lines(std::nullopt, false, 50) == 1);
	// The next battle setup starts the next match: its end is logged again, and a drawn match logs nothing.
	log.reset();
	check(lines(std::nullopt, true, 119) == 0 && lines(1u, true, 119) == 1);
	log.reset();
	check(lines(std::nullopt, true, 357) == 0);
	// A winner byte outside both sides names no winner.
	log.reset();
	check(lines(2u, true, 10) == 0);
}

// A game's start records the values its fight is written with, for watchers. They are taken as the game starts, so values given
// while it runs belong to the next game; a game without them records none.
PBD_TEST(PbdLobbySetDriver, GameStartRecordsTheRankScreens)
{
	sample_document test(2);
	const auto recorded = values({1, 0}, {12, -1});
	test.driver.rank_screens(recorded);
	check(test.begin());
	test.driver.rank_screens(values({2, 2}, {-1, -1}));
	check(test.record(0, phase::vs) && test.record(1, phase::character_intro) && test.publish(2));
	const auto started = test.read(1);
	check(is(started.find("type"), "game_started"));
	const auto* screens = started.find("start")->find("rankScreens");
	check(screens && pbd::rank_stakes::read_values(screens) == recorded);

	for (const auto& kept : {std::optional<game_values>{}, std::optional<game_values>{game_values{}}})
	{
		sample_document plain;
		plain.driver.rank_screens(kept);
		check(plain.begin());
		check(plain.record(0, phase::vs) && plain.record(1, phase::character_intro) && plain.publish(2));
		check(!plain.read(1).find("start")->find("rankScreens"));
	}
}

namespace
{
	// The set event of `type` for game `game`, by its serial; 0 when there is none.
	std::uint64_t event_of(lobby_test_state::sample_document& test, std::string_view type, std::uint32_t game)
	{
		for (std::uint64_t serial = 1; serial <= test.events.last_event(); ++serial)
		{
			const auto value = test.read(serial);
			if (is(value.find("type"), type) && value.find("gameNumber") && value.find("gameNumber")->text == std::to_string(game))
				return serial;
		}
		return 0;
	}

	// A game_started's start without its round call, the one field its game_preparing cannot know yet.
	std::string start_without_round(const pbd::json::json_value& started)
	{
		auto start = *started.find("start");
		std::erase_if(start.fields, [](const auto& field)
			{
				return field.first == "nativeRound";
			});
		return serialize(start);
	}
} // namespace

// Watching from selection begins with a game's game_preparing, and the launcher holds its game_started to the same start: both
// name the game's rank screen values, which the game takes where its command is applied, before its game_preparing is written.
// Values given later (stakes that reached this PC late) wait for the next game, so the two records never differ.
PBD_TEST(PbdLobbySetDriver, GamePreparingNamesTheRankScreensOfItsGameStart)
{
	sample_document test(2, true);
	auto actual = applied(32, 12, 32);
	actual.pending_phase = 4;
	actual.round_ordinal = 1;
	actual.round_random = {0x1234, 0xabcd};
	actual.round_verified = true;
	// Left wins three straight rounds from `origin`; the match end follows eleven boundaries later.
	const auto play = [&](std::uint32_t origin)
	{
		std::uint32_t boundary = origin;
		check(test.record(boundary++, phase::vs, 0, 0, winner::none, actual));
		check(test.record(boundary++, phase::character_intro, 0, 0, winner::none, actual));
		for (std::uint32_t won = 1; won <= 3; ++won)
		{
			check(test.record(boundary++, phase::round_intro, won - 1, 0, winner::none, actual));
			check(test.record(boundary++, phase::fight, won - 1, 0, winner::none, actual));
			check(test.record(boundary++, phase::round_result, won, 0, winner::none, actual));
		}
		check(test.record(boundary, phase::match_end, 3, 0, winner::left, actual));
		check(test.publish(boundary) && test.driver.complete());
		return boundary;
	};
	const auto same_start = [&](std::uint32_t game)
	{
		const auto preparing = event_of(test, "game_preparing", game), started = event_of(test, "game_started", game);
		check(preparing && started && preparing < started);
		const auto prepared = test.read(preparing);
		check(serialize(*prepared.find("start")) == start_without_round(test.read(started)));
		return prepared;
	};

	// Game 1 at 0-0 has nothing at stake, and names no values in either record.
	check(test.begin(true, true, true));
	const auto first_end = play(0);
	check(!same_start(1).find("start")->find("rankScreens"));

	// Game 2 at 1-0 decides the set on a left win: its command's values are in both records.
	const auto deciding = values({1, 2}, {12, -1});
	test.driver.rank_screens(deciding);
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	check(test.driver.continue_game(next, first_end, 0x800000b4));
	test.driver.rank_screens(values({2, 0}, {-1, -1}));
	play(first_end);
	const auto second = same_start(2);
	const auto* screens = second.find("start")->find("rankScreens");
	check(screens && pbd::rank_stakes::read_values(screens) == deciding);
}

// In a session each PC's launcher gives it the set's stakes, which can reach the two PCs at different times, so both announce
// them with every scene barrier. A game's command plans from the stakes both announced at the barrier before it, and from none
// while they differ. Each PC holds the same two words there, so both plan the same values before either writes the game's start.
PBD_TEST(PbdLobbySetDriver, RankStakesAgreeBeforeTheGameStarts)
{
	using namespace pbd::rank_stakes;
	// Every side's stakes have their own word and read back from it exactly; the other side keeps its own bits.
	const std::array<stake_event, 4> events{stake_event::none, stake_event::promote, stake_event::demote, stake_event::place};
	constexpr auto top = pbd::game_profile::top_rank;
	const pbd::rank_stakes::side fixed{stake_event::promote, stake_event::demote, 12, 10};
	std::vector<std::uint32_t> words;
	for (std::uint32_t player = 0; player < 2; ++player)
		for (const auto win : events)
			for (const auto loss : events)
				for (std::uint32_t win_rank = 0; win_rank <= top; ++win_rank)
					for (const std::uint32_t loss_rank : {0u, 9u, 33u, top})
					{
						stakes set{fixed, fixed};
						set[player] = {win, loss, win_rank, loss_rank};
						words.push_back(stakes_word(set));
						check(read_stakes_word(words.back()) == set);
					}
	std::sort(words.begin(), words.end());
	check(std::adjacent_find(words.begin(), words.end()) == words.end(), "two different stakes gave the same word");
	// No stakes read as none, and so do words with a rank past 34 on either side.
	check(!read_stakes_word(0) && !read_stakes_word(stakes_word(stakes{})));
	for (const std::uint32_t shift : {4u, 10u, 20u, 26u})
		check(!read_stakes_word((stakes_word(climbing) & ~(63u << shift)) | (35u << shift)));

	// Both PCs announced the same stakes: both plan the coming game from them.
	const auto both = stakes_word(climbing);
	check(agreed_stakes(both, both) == climbing && plan(*agreed_stakes(both, both), {1, 1}, 2) == values({1, 0}, {12, -1}));
	// The stakes reached one PC after the barrier before the command: both plan from none.
	check(!agreed_stakes(both, 0) && !agreed_stakes(0, both) && !agreed_stakes(0, 0));
	// Stakes that changed on one PC only (a resend the other has not read yet) give none as well.
	const auto resent = stakes_word(stakes{{{stake_event::promote, stake_event::none, 13, 11}, climbing[1]}});
	check(!agreed_stakes(both, resent));
	// Whichever PC decides, from its own word and the other's, it decides the same.
	for (const auto own : {both, resent, 0u})
		for (const auto other : {both, resent, 0u})
			check(agreed_stakes(own, other) == agreed_stakes(other, own));
}

// A set that picks in the game's select counts each game for the PLAYER DATA bar once its continuation confirms it, by the rows
// its result reported.
PBD_TEST(PbdLobbySetDriver, ConfirmedGamesCountForTheCharactersPlayed)
{
	sample_document test(2, true, false, {}, [](manifest& m)
		{
			m.left.records = std::vector<record_group>{record_group{{12}, {4, 1}}};
			m.right.records = std::vector<record_group>{};
		});
	check(test.begin());
	// The left player wins on row 12 against row 32; nothing counts before the lobby confirms it.
	test.won_game();
	auto shown = test.events.shown_records({12, 32});
	check(shown[0] == game_record{4, 1} && shown[1] == game_record{0, 0});
	command next;
	next.kind = command_kind::continue_game;
	next.serial = 1;
	next.game_number = 2;
	next.games = {1, 0};
	check(test.driver.continue_game(next, 11, 0x8000008c));
	shown = test.events.shown_records({12, 32});
	check(shown[0] == game_record{5, 1} && shown[1] == game_record{0, 1});
}

PBD_TEST(PbdLobbySetDriver, RankProfilesAreFrozenAcrossSelectionAndRoundStart)
{
	sample_document test(1, true, false, {}, [](manifest& m)
		{
			m.rank_profiles = true;
			m.left.ranks = std::vector<rank_group>{{{12, 13}, 19}};
			m.right.rank = 10;
		});
	check(test.begin(true, true, true));
	const auto preparing = test.read(1);
	auto actual = applied(17, 13, 32);
	actual.pending_phase = 4;
	actual.round_ordinal = 1;
	actual.round_random = {0x1234, 0xabcd};
	actual.round_verified = true;
	check(test.record(0, phase::vs, 0, 0, winner::none, actual));
	check(test.record(1, phase::character_intro, 0, 0, winner::none, actual));
	check(test.record(2, phase::round_intro, 0, 0, winner::none, actual));
	check(test.publish(3));
	const auto started = test.read(2);
	const auto* profiles = started.find("start")->find("rankProfiles");
	check(preparing.find("start")->find("rankProfiles")->find("left")->find("ranks"));
	check(profiles && profiles->find("left")->find("ranks") && profiles->find("right")->find("rank")->text == "10");
}
