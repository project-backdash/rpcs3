#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_move_catalog.h"
#include "Emu/PBD/core/practice/pbd_move_notation.h"
#include "Emu/PBD/core/practice/pbd_practice_move_list.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

using pbd::test::check;

namespace
{
	using pbd::move_list::u32;
	constexpr u32 bank = 0x20000000, rows = 0x21000000, mapping = 0x22000000,
				  records = 0x23000000, samples = 0x24000000, name = 0x25000000, notation = 0x26000000;

	// A character bank with an untitled row and one move, "Jab" on button 1.
	std::map<u32, u32> one_move_bank()
	{
		std::map<u32, u32> words;
		words[bank + 0x218] = rows;
		words[bank + 0x21c] = 2;
		words[bank + 0x200] = mapping;
		words[bank + 0x204] = 3;
		words[bank + 0x208] = records;
		words[bank + 0x20c] = 1;
		words[bank + 0x210] = samples;
		words[bank + 0x214] = 1;
		words[rows + 44] = 0xffff0000;
		words[rows + 60 + 4] = name;
		words[rows + 60 + 16] = notation;
		words[rows + 60 + 44] = 0x00010001;
		words[rows + 60 + 52] = 2;
		words[rows + 60 + 56] = 3u << 16;
		words[name] = (u32{'J'} << 16) | 'a';
		words[name + 4] = u32{'b'} << 16;
		words[notation] = 0xe0150000;
		words[mapping] = 0;
		words[mapping + 4] = 0;
		words[records] = 1500;
		words[records + 4] = 0;
		words[records + 8] = 0;
		words[records + 12] = 1;
		words[records + 16] = samples;
		words[samples] = 0x00800301;
		words[samples + 4] = 0;
		return words;
	}

	// The game's memory as the reader sees it: whole words and their halves. A word that is not there reads as all ones.
	u32 word_of(const std::map<u32, u32>& words, u32 at)
	{
		const auto found = words.find(at);
		return found == words.end() ? ~0u : found->second;
	}

	u32 half_of(const std::map<u32, u32>& words, u32 at)
	{
		return (word_of(words, at & ~3u) >> ((at & 2) ? 0 : 16)) & 65535u;
	}

	// Two categories of moves, the third move one the dummy cannot do.
	std::vector<pbd::practice::move_list_view::row> two_categories()
	{
		return {{0, "Basic", "", true, false}, {10, "Jab", "1", false, true}, {11, "Right Jab", "2", false, true},
			{12, "Low Sweep", "f,n,d,d/f+4", false, false}, {0, "Throws", "", true, false}, {20, "Throw", "1+3", false, true}};
	}
} // namespace

PBD_TEST(PbdPracticeMoveList, OnlyAWholeAndUnchangedBankGivesTheMoveList)
{
	auto words = one_move_bank();
	const auto word = [&](u32 at)
	{
		return word_of(words, at);
	};
	const auto half = [&](u32 at)
	{
		return half_of(words, at);
	};
	const auto list = pbd::move_list::read_catalog(bank, 9, word, half);
	check(list && list->character == 9 && list->bank == bank && list->entries.size() == 1 &&
			  list->entries[0].id == 1 && list->entries[0].name == u"Jab" && list->entries[0].notation == u"\ue015" &&
			  list->entries[0].command_id == 1 && list->entries[0].variants == 1 && list->entries[0].conditions == 2 && list->entries[0].execution == 3,
		"catalog ids retain their character and stock descriptor ordinal; empty headers are not choices");
	check(list->headers.empty(), "a row without commands and without a readable title is no category");
	const auto command = pbd::move_list::read_command(bank, 1, word, half);
	check(command && command->record == 0 && command->samples.size() == 1 && command->samples[0][0] == 0x80 &&
			  command->samples[0][1] == 0x301,
		"the reader preserves stock command flags for the executor");
	check(!pbd::move_list::read_command(bank, 3, word, half) && !pbd::move_list::read_catalog(bank, 64, word, half),
		"out-of-range command and character ids are refused");
	words[bank + 0x204] = 2;
	check(pbd::move_list::read_catalog(bank, 9, word, half), "a move may use the bank's last command");
	words[bank + 0x204] = 3;
	words[records + 16] = samples + 2;
	check(!pbd::move_list::read_command(bank, 1, word, half) && !pbd::move_list::read_catalog(bank, 9, word, half),
		"a command outside an aligned sample-table entry cannot become a picker choice");
	words[records + 16] = samples;
	words[records + 12] = 4097;
	check(!pbd::move_list::read_command(bank, 1, word, half), "an oversized command cannot allocate an unbounded tape");
	words[records + 12] = 1;
	words[bank + 0x21c] = 4097;
	check(!pbd::move_list::read_catalog(bank, 9, word, half), "an oversized descriptor list cannot allocate unbounded rows");
	words[bank + 0x21c] = 2;
	words[rows + 60 + 44] = 0x000100ff;
	check(!pbd::move_list::read_catalog(bank, 9, word, half), "every advertised variant stays inside the command map");
	words[rows + 60 + 44] = 0x00010001;
	words[name] = 0xd8000000;
	check(!pbd::move_list::read_catalog(bank, 9, word, half), "a broken surrogate is not a display label");
	words[name] = (u32{'J'} << 16) | 'a';
	unsigned reads = 0;
	const auto changed = [&](u32 at)
	{
		return at == bank + 0x218 && ++reads > 1 ? rows + 60 : word(at);
	};
	check(!pbd::move_list::read_catalog(bank, 9, changed, half), "a replaced bank table cannot publish stale descriptor ids");
	check(reads >= 2, "the table changed between the first and last reads");
}

PBD_TEST(PbdPracticeMoveList, ATitledRowIsTheCategoryOfTheMovesAfterIt)
{
	auto words = one_move_bank();
	words[rows + 4] = name + 0x100;
	words[name + 0x100] = (u32{'T'} << 16) | 'h';
	words[name + 0x104] = (u32{'r'} << 16) | 'o';
	words[name + 0x108] = (u32{'w'} << 16) | 's';
	words[name + 0x10c] = 0;
	const auto word = [&](u32 at)
	{
		return word_of(words, at);
	};
	const auto half = [&](u32 at)
	{
		return half_of(words, at);
	};
	const auto with_title = pbd::move_list::read_catalog(bank, 9, word, half);
	check(with_title && with_title->entries.size() == 1 && with_title->headers.size() == 1 && with_title->headers[0].position == 0 &&
			  with_title->headers[0].name == u"Throws",
		"a titled row without commands is the category of the moves after it");
}

PBD_TEST(PbdPracticeMoveList, ACommandReadsAsNotationText)
{
	using pbd::move_list::notation_text;
	check(notation_text(u"\ue015") == "1" && notation_text(u"\ue017") == "1+2" && notation_text(u"\ue023") == "1+2+3+4",
		"a button glyph is its buttons");
	check(notation_text(u"\ue002\ue015") == "d/f+1", "a direction straight before a button is one input");
	check(notation_text(u"\ue015,\ue016") == "1,2" && notation_text(u"\ue004,\ue004\ue016") == "f,f+2", "the label's own commas stay");
	check(notation_text(u"\ue00a\ue01c") == "D/F+4", "a held direction is in capitals");
	check(notation_text(u"\ue004\ue004") == "f f" && notation_text(u"\ue015\ue016") == "1 2", "other glyphs that touch are kept apart");
	check(notation_text(u" \ue001 , \ue015 ") == "d, 1" && notation_text(u"\ue010\ue015") == "1", "spaces are tidied and an unknown glyph has no text");
	check(notation_text(u"WS\ue016") == "WS 2" || notation_text(u"WS\ue016") == "WS2", "text before a button stays readable");
}

PBD_TEST(PbdPracticeMoveList, ACommandReadsAsArrowsAndButtonGlyphs)
{
	// The same commands as the overlay's glyph tokens: arrows facing right, held ones marked, buttons as the lit cluster.
	using pbd::move_list::notation_glyphs;
	check(notation_glyphs(u"\ue002\ue015") == "{arrow_dr}+{cluster_1}", "d/f+1 is the down-forward arrow and button 1");
	check(notation_glyphs(u"\ue017") == "{cluster_3}" && notation_glyphs(u"\ue023") == "{cluster_15}", "a chord is one cluster");
	check(notation_glyphs(u"\ue00a\ue01c") == "{held:arrow_dr}+{cluster_8}", "a held direction is marked held");
	check(notation_glyphs(u"\ue004,\ue004\ue016") == "{arrow_r},{arrow_r}+{cluster_2}" && notation_glyphs(u"\ue004\ue004") == "{arrow_r} {arrow_r}",
		"commas stay and inputs that touch are kept apart");
	check(notation_glyphs(u"\ue000\ue001\ue003\ue005\ue006\ue007") == "{arrow_dl} {arrow_d} {arrow_l} {arrow_ul} {arrow_u} {arrow_ur}",
		"every direction has its arrow");
	check(notation_glyphs(u"SS{\ue015}") == "SS {cluster_1}" || notation_glyphs(u"SS{\ue015}") == "SS{cluster_1}", "the label's own braces are left out");
}

PBD_TEST(PbdPracticeMoveList, TheHighlightMovesThroughMovesAndCategories)
{
	namespace view = pbd::practice::move_list_view;
	view::state list;
	list.open_on(view::offense_target, two_categories(), {});
	check(list.open && list.target == view::offense_target && list.focus == 1 && list.first == 0 && list.chosen.empty(), "the list opens on its first move");
	list.step(true);
	check(list.focus == 2, "Down moves to the next move");
	list.step(true);
	list.step(true);
	check(list.focus == 5, "category titles are passed over");
	list.step(true);
	check(list.focus == 1, "Down wraps to the first move");
	list.step(false);
	check(list.focus == 5, "Up wraps to the last move");
	list.category(false);
	check(list.focus == 1, "L1 from a category's first move goes to the one before");
	list.category(true);
	check(list.focus == 5, "R1 goes to the next category's first move");
	list.category(true);
	check(list.focus == 5, "past the last category R1 stays on the last move");
	list.focus = 3;
	list.category(false);
	check(list.focus == 1, "L1 inside a category goes to its first move");
}

PBD_TEST(PbdPracticeMoveList, CrossTurnsAMoveOnAndOff)
{
	namespace view = pbd::practice::move_list_view;
	view::state list;
	list.open_on(view::offense_target, two_categories(), {});
	check(list.toggle() && list.on(10) && list.chosen == std::vector<std::uint32_t>{10}, "Cross turns a move on");
	list.focus = 5;
	check(list.toggle() && list.chosen == std::vector<std::uint32_t>{10, 20} && list.chosen_name().empty(), "several moves can be on");
	check(list.toggle() && list.chosen == std::vector<std::uint32_t>{10} && list.chosen_name() == "Jab", "and Cross turns one off again");
	list.focus = 3;
	check(!list.toggle() && list.chosen == std::vector<std::uint32_t>{10}, "a move the dummy cannot do stays off");
}

PBD_TEST(PbdPracticeMoveList, AReopenedListKeepsTheMovesStillInIt)
{
	namespace view = pbd::practice::move_list_view;
	const auto rows = two_categories();
	view::state reopened;
	reopened.open_on(view::offense_target, rows, {20, 99, 20});
	check(reopened.chosen == std::vector<std::uint32_t>{20} && reopened.focus == 5,
		"reopening keeps the moves still in the list and highlights the first one on");
	reopened.open_on(view::offense_target, rows, {12, 20});
	check(reopened.focus == 3 && reopened.on(12));
	check(reopened.toggle() && reopened.chosen == std::vector<std::uint32_t>{20}, "a saved unavailable move can be removed");
	check(!reopened.toggle() && reopened.chosen == std::vector<std::uint32_t>{20}, "an unavailable move cannot be added again");
}

PBD_TEST(PbdPracticeMoveList, ALongListScrollsWithTheHighlight)
{
	namespace view = pbd::practice::move_list_view;
	// A long list keeps the highlighted move in view, with its category title when it is at the top.
	std::vector<view::row> many{{0, "Category", "", true, false}};
	for (std::uint32_t i = 0; i < 40; ++i)
		many.push_back({100 + i, "Move " + std::to_string(i), "1", false, true});
	view::state longer;
	longer.open_on(0, many, {});
	for (std::uint32_t i = 0; i < 20; ++i)
		longer.step(true);
	check(longer.focus == 21 && longer.first + view::visible_rows - 1 == 21, "moving down scrolls the list one row at a time");
	longer.page(true);
	check(longer.focus == 35 && longer.focus < longer.first + view::visible_rows, "Right moves a page and keeps the move in view");
	longer.page(true);
	check(longer.focus == 40, "a page stops at the last move");
	longer.page(false);
	longer.page(false);
	longer.page(false);
	check(longer.focus == 1 && longer.first == 0, "back at the top the category title shows again");
}

PBD_TEST(PbdPracticeMoveList, AFullSelectionRefusesAnotherMove)
{
	namespace view = pbd::practice::move_list_view;
	std::vector<view::row> many{{0, "Category", "", true, false}};
	for (std::uint32_t i = 0; i <= view::max_chosen; ++i)
		many.push_back({100 + i, "Move " + std::to_string(i), "1", false, true});
	view::state longer;
	longer.open_on(view::offense_target, std::move(many), {});
	for (std::uint32_t i = 0; i < view::max_chosen; ++i)
	{
		longer.focus = 1 + i;
		check(longer.toggle());
	}
	check(longer.chosen.size() == view::max_chosen);
	const auto full = longer.chosen;
	longer.focus = 1 + view::max_chosen;
	check(!longer.toggle() && longer.chosen == full, "a full selection refuses another distinct move");
	longer.focus = 1;
	check(longer.toggle() && !longer.on(100) && longer.chosen.size() == view::max_chosen - 1, "a full selection still allows removal");
	longer.focus = 1 + view::max_chosen;
	check(longer.toggle() && longer.on(100 + view::max_chosen) && longer.chosen.size() == view::max_chosen,
		"removal makes room for the previously refused move");
}

PBD_TEST(PbdPracticeMoveList, ARecordingSlotHoldsOneMove)
{
	namespace view = pbd::practice::move_list_view;
	const std::vector<view::row> rows{{0, "Basic", "", true, false}, {10, "Jab", "1", false, true},
		{11, "Right Jab", "2", false, true}, {12, "Unavailable", "", false, false}};
	for (std::uint32_t slot = 0; slot < view::offense_target; ++slot)
	{
		view::state list;
		list.open_on(slot, rows, {11, 10, 99});
		check(list.single_choice() && list.chosen == std::vector<std::uint32_t>{10} && list.focus == 1,
			"A recording slot opens with one available saved choice");
		list.focus = 2;
		check(list.toggle() && list.chosen == std::vector<std::uint32_t>{11} && list.chosen_name() == "Right Jab",
			"A new move replaces the recording slot's previous move");
		list.focus = 3;
		check(!list.toggle() && list.chosen == std::vector<std::uint32_t>{11}, "An unavailable move cannot replace a saved move");
		list.focus = 2;
		check(list.toggle() && list.chosen.empty(), "The recording slot's selected move can still be turned off");
	}
}

PBD_TEST(PbdPracticeMoveList, ACombinedReactionMustFitBeforeReplacingEitherList)
{
	namespace view = pbd::practice::move_list_view;
	std::vector<view::row> rows;
	std::vector<std::uint32_t> both;
	for (std::uint32_t i = 1; i <= view::max_chosen + 2; ++i)
	{
		both.push_back(i);
		rows.push_back({i, "Move", "1", false, true});
	}
	view::state list;
	list.open_on(view::offense_target, std::move(rows), std::move(both));
	list.focus = 0;
	check(list.toggle() && list.changed && !list.can_apply());
	list.focus = 1;
	check(list.toggle() && list.can_apply());
}
