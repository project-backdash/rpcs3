#include "pbd_test.h"
#include "failing_allocations.h"

#include "Emu/PBD/core/match/pbd_set_notices_layout.h"
#include "Emu/PBD/core/match/pbd_vs_cards.h"

using pbd::test::check;

// Game 2 of a first-to-2 set, 1-0, seen by the Right player.
static pbd::vs_cards::set_view second_game()
{
	using namespace pbd::vs_cards;
	set_view set;
	set.names = {"Ant", "Koi"};
	set.characters = {"FIGHTER BRAVO", "FIGHTER ALPHA-1"};
	set.plates = {plate{plate::kind::placing, 0, 2, 5}, plate{plate::kind::rank, 12, 0, 0}};
	set.local = 1;
	set.game_number = 2;
	set.first_to = 2;
	set.games = pbd::rank_stakes::score{1, 0};
	return set;
}

PBD_TEST(PbdVsCards, TheCardsShowOnTheVsScreenOnly)
{
	using namespace pbd::vs_cards;
	const auto set = second_game();

	// The VS screen shows the cards; the loads around it, the select, a fight and every other scene hide them.
	check(vs_scene(10));
	for (const u32 scene : {0u, 1u, 2u, 3u, 8u, 9u, 11u, 12u, 16u, 17u})
		check(!vs_scene(scene) && !compose(set, scene).visible);

	const auto shown = compose(set, 10);
	check(shown.visible && shown.local == 1 && shown.first_to == 2 && shown.games == std::array<u32, 2>{1, 0});
	check(shown.cards[0].name == "Ant" && shown.cards[0].character == "FIGHTER BRAVO" && shown.cards[0].shown == set.plates[0]);
	check(shown.cards[1].name == "Koi" && shown.cards[1].character == "FIGHTER ALPHA-1" && shown.cards[1].shown.rank == 12);
	// A watcher knows no score: the cards carry none.
	auto watched = set;
	watched.games.reset();
	check(compose(watched, 10).visible && !compose(watched, 10).games);
	// No game number (no manifest yet) or a role past the two sides draws nothing.
	auto unset = set;
	unset.game_number = 0;
	check(!compose(unset, 10).visible);
	auto stray = set;
	stray.local = 2;
	check(!compose(stray, 10).visible);
	// No stakes (outside Ranked, or before rank_stakes arrives): no stake word.
	check(shown.cards[0].stake == stake_word::none && shown.cards[1].stake == stake_word::none);
}

PBD_TEST(PbdVsCards, AWatchersCardsLieOverItsCoverWhileItIsUp)
{
	using namespace pbd::vs_cards;
	// A fighter's cards draw over the stock VS screen; a watcher's over its cover only while the cover is up. A watch
	// in view shows the game's VS screen, including a game adopted from the held match checkpoint.
	check(!compose(second_game(), 10).over_cover);
	check(watch_over_cover(true, false));
	check(!watch_over_cover(true, true));
	check(!watch_over_cover(false, false) && !watch_over_cover(false, true));
	set_view watcher;
	watcher.names = {"Ant", "Koi"};
	watcher.game_number = 2;
	watcher.first_to = 3;
	watcher.over_cover = watch_over_cover(true, false);
	const auto covered = compose(watcher, 10);
	check(covered.visible && covered.over_cover && !covered.games && covered.first_to == 3 && covered.cards[0].name == "Ant" &&
		  covered.cards[1].name == "Koi");
	check(!compose(watcher, 12).visible);
}

// Over the game's VS screen nothing reaches the game's art: the stake word ends above the game's name bar (its top at 438)
// and the set's length sits below the game's W/L bars (their foot about 590).
static_assert(pbd::set_notices::layout::vs_game_stake_top + pbd::set_notices::layout::stake_h <= 438.f);
static_assert(pbd::set_notices::layout::vs_caption_y > 590.f);

PBD_TEST(PbdVsCards, OnlyChangedCardsMoveTheRevision)
{
	using namespace pbd::vs_cards;
	const auto shown = compose(second_game(), 10);
	// Publication: equal cards do not move the revision; hiding does.
	const u64 before = revision();
	publish(7, shown);
	const u64 first = revision();
	check(first == before + 1);
	publish(7, shown);
	check(revision() == first);
	check(load().visible && load().generation == 7 && load().cards[1].character == "FIGHTER ALPHA-1");
	hide(7);
	check(revision() == first + 1 && !load().visible);
}

// A Ranked set's stake words: only a game that can end the set shows one, and each player's card shows its own.
PBD_TEST(PbdVsCards, StakeWordsFollowTheScore)
{
	using namespace pbd::vs_cards;
	using pbd::rank_stakes::event;
	set_view set;
	set.names = {"Ant", "Koi"};
	set.local = 0;
	set.first_to = 2;
	// Ant ranks up to 11 with a set win; Koi drops to 10 with a set loss.
	set.stakes = pbd::rank_stakes::stakes{{{event::promote, event::none, 11, 10}, {event::none, event::demote, 11, 10}}};
	const auto at = [&](u32 game, u32 left, u32 right)
	{
		auto view = set;
		view.game_number = game;
		view.games = pbd::rank_stakes::score{left, right};
		return compose(view, 10);
	};
	const auto words = [](const snapshot& cards)
	{
		return std::array<stake_word, 2>{cards.cards[0].stake, cards.cards[1].stake};
	};
	using pair = std::array<stake_word, 2>;
	// Game 1 at 0-0 shows nothing.
	const auto first = at(1, 0, 0);
	check(first.visible && words(first) == pair{stake_word::none, stake_word::none});
	// Game 2 at 1-0: Ant's win ends the set, Koi's loss ends it.
	const auto ahead = at(2, 1, 0);
	check(words(ahead) == pair{stake_word::promotion, stake_word::demotion});
	// Game 2 at 0-1: neither stake can be decided in this game.
	check(words(at(2, 0, 1)) == pair{stake_word::none, stake_word::none});
	// Game 3 at 1-1: both, each on its own card.
	check(words(at(3, 1, 1)) == pair{stake_word::promotion, stake_word::demotion});
	// A drawn game is played again under its number at the same score, and shows the same.
	check(at(2, 1, 0) == ahead);
	// The stakes are each player's own: at 0-1 a demoting loss for Ant is at stake.
	auto risky = set;
	risky.stakes = pbd::rank_stakes::stakes{{{event::none, event::demote, 11, 10}, {}}};
	risky.game_number = 2;
	risky.games = pbd::rank_stakes::score{0, 1};
	check(words(compose(risky, 10)) == pair{stake_word::demotion, stake_word::none});
	// One player with both at 1-1 (a high-swing player): the promotion chance, as the game shows it.
	auto both = set;
	both.stakes = pbd::rank_stakes::stakes{{{event::promote, event::demote, 12, 10}, {}}};
	both.game_number = 3;
	both.games = pbd::rank_stakes::score{1, 1};
	check(compose(both, 10).cards[0].stake == stake_word::promotion);
	// Placement names no chance and no risk, nor do a win with no change or a demotion on a win.
	auto placing = set;
	placing.stakes = pbd::rank_stakes::stakes{{{event::place, event::place, 12, 0}, {event::none, event::none, 3, 3}}};
	placing.game_number = 3;
	placing.games = pbd::rank_stakes::score{1, 1};
	check(words(compose(placing, 10)) == pair{stake_word::none, stake_word::none});
	// Without a known score nothing is at stake; outside the VS screens nothing is drawn.
	auto unknown = set;
	unknown.game_number = 2;
	check(words(compose(unknown, 10)) == pair{stake_word::none, stake_word::none});
	auto fight = set;
	fight.game_number = 2;
	fight.games = pbd::rank_stakes::score{1, 0};
	check(!compose(fight, 16).visible && compose(fight, 16).cards[0].stake == stake_word::none);
}

PBD_TEST(PbdVsCards, LosingANameCopyDoesNotPreventHidingOrPublishingAgain)
{
	using namespace pbd::vs_cards;
	auto set = second_game();
	const std::string name(64, 'K');
	set.names[1] = name;
	bool copied;
	{
		pbd::test::failing_allocations fail;
		copied = publish_view(18, set, pbd::supported_game::scene::vs_screen);
		hide(18);
	}
	check(!copied && !load().visible);
	check(publish_view(18, set, pbd::supported_game::scene::vs_screen));
	check(load().cards[1].name == name);
	hide(18);
}
