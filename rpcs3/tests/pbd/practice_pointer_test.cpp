#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"
#include "Emu/PBD/core/practice/pbd_practice_mouse.h"
#include "Emu/PBD/core/display/pbd_game_overlay_model.h"
#include "Emu/PBD/core/practice/pbd_practice_stage.h"

#include <array>
#include <cstdint>
#include <limits>

using pbd::test::check;

namespace
{
	// One list row and one page tab. The pointer state is the process's own, so each menu starts with nothing queued.
	pbd::practice::mouse::layout one_row_menu()
	{
		using namespace pbd::practice::mouse;
		layout view;
		view.owner = {1, 0, 1, 1};
		view.active = true;
		view.row_count = 1;
		view.page_count = 1;
		view.rows[0] = {204, 251, 872, 36, 1};
		view.pages[0] = {494, 168, 286, 32, 1};
		publish({});
		publish(view);
		return view;
	}

	// The two-column Practice menu: eight rail categories at top 160 + 30n (x 56..372), list rows at x 396..1208, up to
	// twelve rows.
	pbd::practice::mouse::layout two_column_menu()
	{
		using namespace pbd::practice::mouse;
		layout menu;
		menu.owner = {3, 1, 1, 1};
		menu.active = true;
		for (std::uint32_t i = 0; i < pbd::practice::categories::count; ++i)
			menu.pages[menu.page_count++] = {56, 160.f + 30 * static_cast<float>(i), 316, 28, i};
		for (std::uint32_t i = 0; i < 12; ++i)
			menu.rows[menu.row_count++] = {396, 160.f + 30 * static_cast<float>(i), 812, 28, i};
		publish({});
		publish(menu);
		return menu;
	}
} // namespace

PBD_TEST(PbdPracticePointer, AClickHitsItsRowAtEveryWindowSize)
{
	using namespace pbd::practice::mouse;
	const auto view = one_row_menu();
	for (const auto dimensions : std::array<std::array<float, 2>, 4>{{{1280, 720}, {1920, 1080}, {1600, 900}, {2240, 1260}}})
	{
		check(pointer(600 * dimensions[0] / 1280, 260 * dimensions[1] / 720, dimensions[0], dimensions[1], true),
			"scaled client click must hit the rendered row");
		const auto next = take(view.owner);
		check(next && next->kind == action::choose_row && next->value == 1, "DPI and window size must not change row identity");
	}
	check(pointer(600, 380, 1280, 720, true, 0, 120), "letterboxed window must hit the row inside its game viewport");
	const auto letterboxed = take(view.owner);
	check(letterboxed && letterboxed->value == 1 && !pointer(600, 10, 1280, 720, true, 0, 120), "black bars must not activate menu rows");
	check(pointer(760, 260, 1280, 720, true, 160, 0), "pillarboxed window must subtract the horizontal game margin");
	const auto pillarboxed = take(view.owner);
	check(pillarboxed && pillarboxed->value == 1 && !pointer(10, 260, 1280, 720, true, 160, 0), "horizontal black bars must not activate menu rows");
}

PBD_TEST(PbdPracticePointer, ATabHighlightsUnderThePointerAndOpensOnAClick)
{
	using namespace pbd::practice::mouse;
	const auto view = one_row_menu();
	check(pointer(520, 180, 1280, 720, false) && hovered_page(view.owner) == 1 && !take(view.owner), "tab hover highlights without changing page");
	check(!pointer(520, -1, 1280, 720, false) && hovered_page(view.owner) == -1, "leaving the game viewport must clear tab hover");
	check(pointer(520, 180, 1280, 720, true), "tab click must hit the rendered tab");
	const auto page = take(view.owner);
	check(page && page->kind == action::choose_page && page->value == 1, "tab click must carry its page identity");
}

PBD_TEST(PbdPracticePointer, AClickOnAnEarlierMenuIsDropped)
{
	using namespace pbd::practice::mouse;
	auto view = one_row_menu();
	for (unsigned i = 0; i < 100; ++i)
		pointer(600, 260, 1280, 720, false);
	const auto hover = take(view.owner);
	check(hover && hover->kind == action::hover_row && !take(view.owner), "pointer motion must coalesce without flooding the input boundary");
	pointer(600, 260, 1280, 720, true);
	view.owner.context = 1;
	publish(view);
	check(!take(view.owner), "changing page must discard an old-page click before its row action");
	pointer(600, 260, 1280, 720, true);
	view.owner.generation = 2;
	publish(view);
	check(!take(view.owner), "reopening the menu must discard an old menu's click");
	pointer(600, 260, 1280, 720, true);
	++view.owner.emulation;
	publish(view);
	check(!take(view.owner), "a replacement emulation must reject old clicks even when it reuses menu numbers");
	pointer(600, 260, 1280, 720, true);
	++view.owner.revision;
	publish(view);
	check(!take(view.owner), "a new visit to the same decision must reject its earlier queued click");
}

PBD_TEST(PbdPracticePointer, EachRailCategoryAndRowAnswersAClick)
{
	using namespace pbd::practice::mouse;
	const auto menu = two_column_menu();
	check(pointer(800, 160 + 30 * 11 + 14, 1280, 720, true), "the twelfth list row must be clickable");
	const auto twelfth = take(menu.owner);
	check(twelfth && twelfth->kind == action::choose_row && twelfth->value == 11, "list rows keep their absolute values");
	check(pointer(120, 160 + 30 * 2 + 14, 1280, 720, true), "a rail item must be clickable");
	const auto rail = take(menu.owner);
	check(rail && rail->kind == action::choose_page && rail->value == 2, "a rail click switches to its page");
	check(pointer(120, 160 + 30 * 6 + 14, 1280, 720, true), "the seventh rail category (Settings) must be clickable");
	const auto settings_category = take(menu.owner);
	check(settings_category && settings_category->kind == action::choose_page && settings_category->value == pbd::practice::categories::settings,
		"the seventh rail click carries Settings' category");
	check(pointer(120, 160 + 30 * 7 + 14, 1280, 720, true), "the eighth rail category (Exit Practice) must be clickable");
	const auto last_category = take(menu.owner);
	check(last_category && last_category->kind == action::choose_page && last_category->value == pbd::practice::categories::exit_practice,
		"the last rail click carries Exit Practice's category");
	check(!pointer(380, 200, 1280, 720, true) && !take(menu.owner), "the column gap between rail and list must not act");
}

PBD_TEST(PbdPracticePointer, EachControlBarGroupAnswersAClick)
{
	using namespace pbd::practice::mouse;
	using pbd::practice::prompt_action;
	using pbd::practice::prompt_second_key;
	auto menu = two_column_menu();
	// Control bar: each clickable group is a target; a pair splits into one target per key. Hover marks the group without
	// queuing anything, and a click queues the group's action.
	menu.prompts[0] = {{52, 680, 90, 26, static_cast<std::uint32_t>(prompt_action::confirm)}, 0};
	menu.prompts[1] = {{168, 680, 70, 26, static_cast<std::uint32_t>(prompt_action::back)}, 1};
	menu.prompts[2] = {{264, 680, 30, 26, static_cast<std::uint32_t>(prompt_action::frequency)}, 2};
	menu.prompts[3] = {{294, 680, 90, 26, static_cast<std::uint32_t>(prompt_action::frequency) | prompt_second_key}, 2};
	menu.prompt_count = 4;
	publish(menu);
	check(pointer(100, 693, 1280, 720, false) && hovered_prompt(menu.owner) == 0 && !take(menu.owner),
		"hovering a control-bar group highlights it without acting");
	check(pointer(200, 693, 1280, 720, true) && hovered_prompt(menu.owner) == 1, "a control-bar group must be clickable");
	const auto back = take(menu.owner);
	check(back && back->kind == action::prompt && back->value == static_cast<std::uint32_t>(prompt_action::back),
		"a control-bar click carries its group's action");
	check(pointer(270, 693, 1280, 720, true) && pointer(320, 693, 1280, 720, true) && hovered_prompt(menu.owner) == 2,
		"both halves of a pair belong to one group");
	const auto lower = take(menu.owner), higher = take(menu.owner);
	check(lower && higher && lower->value == static_cast<std::uint32_t>(prompt_action::frequency) &&
			  higher->value == (static_cast<std::uint32_t>(prompt_action::frequency) | prompt_second_key),
		"the first key of a pair lowers and the second raises");
	check(!pointer(150, 693, 1280, 720, true) && hovered_prompt(menu.owner) == -1 && !take(menu.owner),
		"the gap between control-bar groups must not act");
}

PBD_TEST(PbdPracticePointer, TheFrequencyPickerStepsDownAndUp)
{
	using namespace pbd::practice::mouse;
	auto menu = two_column_menu();
	// Frequency picker on the focused filled slot: L1 / left chevron step down, right chevron / R1 step up.
	menu.steppers[0] = {696, 160, 40, 28, 0};
	menu.steppers[1] = {768, 160, 40, 28, 1};
	menu.stepper_count = 2;
	publish(menu);
	check(pointer(700, 174, 1280, 720, true), "the L1 side of the picker must be clickable");
	const auto down = take(menu.owner);
	check(down && down->kind == action::frequency && down->value == 0, "the L1 side lowers the frequency");
	check(pointer(800, 174, 1280, 720, true), "the R1 side of the picker must be clickable");
	const auto up = take(menu.owner);
	check(up && up->kind == action::frequency && up->value == 1, "the R1 side raises the frequency");
	check(pointer(700, 174, 1280, 720, false), "hovering the picker stays on the row");
	check(!take(menu.owner), "hovering the picker must not change the frequency");
	check(pointer(900, 174, 1280, 720, true), "the rest of the slot row still opens its dropdown");
	const auto slot = take(menu.owner);
	check(slot && slot->kind == action::choose_row && slot->value == 0, "a row click outside the picker chooses the row");
	menu.owner.context = 1u << 16;
	publish(menu);
	wheel(false);
	check(pointer(800, 174, 1280, 720, true));
	const auto next = take(menu.owner);
	check(next && next->kind == action::scroll);
	menu.owner.context = 2u << 16;
	publish(menu);
	check(!take(menu.owner), "the previous slot's arrow cannot change the next frequency");
}

PBD_TEST(PbdPracticePointer, AnOpenListTakesEveryClick)
{
	using namespace pbd::practice::mouse;
	using pbd::practice::prompt_action;
	const auto menu = two_column_menu();
	// Open dropdown: only its options answer the pointer; a click anywhere else closes it without a change.
	layout open = menu;
	open.owner.context = 129;
	open.modal = true;
	open.stepper_count = 0;
	open.option_count = 2;
	open.options[0] = {849, 159, 409, 30, 0};
	open.options[1] = {849, 189, 409, 30, 1};
	open.prompts[0] = {{52, 680, 90, 26, static_cast<std::uint32_t>(prompt_action::back)}, 1};
	open.prompt_count = 1;
	publish(open);
	check(pointer(100, 693, 1280, 720, true), "the control bar must stay clickable while a dropdown is open");
	const auto cancel = take(open.owner);
	check(cancel && cancel->kind == action::prompt && cancel->value == static_cast<std::uint32_t>(prompt_action::back) && !take(open.owner),
		"a control-bar click over an open dropdown is its action, not a dismiss");
	for (unsigned i = 0; i < 10; ++i)
		pointer(900, 200, 1280, 720, false);
	const auto hover_option = take(open.owner);
	check(hover_option && hover_option->kind == action::hover_option && hover_option->value == 1 && !take(open.owner),
		"option hover must coalesce and carry the option index");
	check(pointer(900, 170, 1280, 720, true), "an option must be clickable");
	const auto pick = take(open.owner);
	check(pick && pick->kind == action::choose_option && pick->value == 0, "an option click picks that option");
	check(!pointer(120, 174, 1280, 720, false) && hovered_page(open.owner) == -1 && !take(open.owner),
		"rail and rows must not react to hover while a dropdown is open");
	check(pointer(120, 174, 1280, 720, true), "a click outside the open dropdown is consumed");
	const auto dismiss = take(open.owner);
	check(dismiss && dismiss->kind == action::dismiss && !take(open.owner), "a click outside the open dropdown only closes it");
	pointer(900, 170, 1280, 720, true);
	publish(menu);
	check(!take(menu.owner), "closing the dropdown discards an option click queued in its context");
}

PBD_TEST(PbdPracticePointer, AQuestionTakesEveryClick)
{
	using namespace pbd::practice::mouse;
	using pbd::practice::prompt_action;
	const auto menu = two_column_menu();
	// A question stacked over the list (its own context): Yes and No are its options, the control bar still answers,
	// and a click anywhere else closes it unanswered.
	layout question = menu;
	question.owner.context = 256 + pbd::practice::categories::exit_practice;
	question.modal = true;
	question.stepper_count = 0;
	question.option_count = 2;
	question.options[0] = {381, 361, 518, 28, pbd::practice::answer_yes};
	question.options[1] = {381, 391, 518, 28, pbd::practice::answer_no};
	question.prompts[0] = {{52, 680, 90, 26, static_cast<std::uint32_t>(prompt_action::confirm)}, 0};
	question.prompt_count = 1;
	pointer(800, 160 + 30 * 11 + 14, 1280, 720, true);
	publish(question);
	check(!take(question.owner), "a row click queued before the question opened must not answer it");
	check(pointer(640, 400, 1280, 720, false), "hovering an answer must be seen");
	const auto hover_no = take(question.owner);
	check(hover_no && hover_no->kind == action::hover_option && hover_no->value == pbd::practice::answer_no, "hover carries the answer");
	check(pointer(640, 370, 1280, 720, true), "an answer must be clickable");
	const auto yes = take(question.owner);
	check(yes && yes->kind == action::choose_option && yes->value == pbd::practice::answer_yes, "a click on Yes chooses Yes");
	check(!pointer(120, 174, 1280, 720, false) && hovered_page(question.owner) == -1 && !take(question.owner),
		"the rail must not react while a question is open");
	check(pointer(800, 200, 1280, 720, true), "a click on the list behind a question is consumed");
	const auto outside = take(question.owner);
	check(outside && outside->kind == action::dismiss && !take(question.owner), "a click outside the question only closes it");
	check(pointer(100, 693, 1280, 720, true), "the control bar stays clickable over a question");
	const auto confirm = take(question.owner);
	check(confirm && confirm->kind == action::prompt && confirm->value == static_cast<std::uint32_t>(prompt_action::confirm),
		"a control-bar click over a question is its action");
	publish({});
}

PBD_TEST(PbdPracticePointer, AScrolledRowKeepsItsSetting)
{
	using namespace pbd::practice::mouse;
	auto view = one_row_menu();
	view.rows[0].value = 8;
	publish(view);
	pointer(600, 260, 1280, 720, true);
	const auto scrolled = take(view.owner);
	check(scrolled && scrolled->value == 8, "scrolling must retain the logical setting rather than reusing the visible row number");
}

PBD_TEST(PbdPracticePointer, TheWheelAndARightClickAreMenuActions)
{
	using namespace pbd::practice::mouse;
	auto view = one_row_menu();
	wheel(false);
	const auto scroll = take(view.owner);
	check(scroll && scroll->kind == action::scroll && scroll->value == 1, "wheel must stay a scoped menu action");
	back();
	const auto previous = take(view.owner);
	check(previous && previous->kind == action::back, "right-click uses the menu's Back action");
	back();
	++view.owner.revision;
	publish(view);
	check(!take(view.owner), "a right-click cannot back out of a replacement decision");
}

PBD_TEST(PbdPracticePointer, APointerOutsideTheWindowHitsNothing)
{
	using namespace pbd::practice::mouse;
	const auto view = one_row_menu();
	check(!pointer(-1, 260, 1280, 720, true) && !pointer(600, 260, 0, 720, true) &&
			  !pointer(std::numeric_limits<float>::quiet_NaN(), 260, 1280, 720, true) && !take(view.owner),
		"invalid pointer positions cannot activate a row");
}

PBD_TEST(PbdPracticePointer, ClosingTheMenuClearsItsTargetsAndKeepsAHeldButton)
{
	using namespace pbd::practice::mouse;
	const auto view = one_row_menu();
	pointer(600, 260, 1280, 720, true);
	captured_buttons().store(true);
	publish({});
	check(!take(view.owner) && !pointer(600, 260, 1280, 720, true), "closing the menu clears pending actions and all hit targets");
	back();
	check(!take(view.owner), "right-click on a closed menu cannot become a game input");
	check(captured_buttons().load(), "a closing click must still own its held button until Qt receives release");
	captured_buttons().store(false);
}

namespace
{
	// The page as Practice lays it out for the next picture.
	template <typename Count>
	pbd::practice::page_window laid_out(Count rows, std::uint32_t selected, const pbd::practice::page_window& before)
	{
		using pbd::practice::visible_menu_rows;
		constexpr std::uint32_t capacity = pbd::game_overlay::max_rows;
		if constexpr (requires { visible_menu_rows(rows, selected, capacity, before.first); })
			return visible_menu_rows(rows, selected, capacity, before.first);
		else
			return visible_menu_rows(rows, selected, capacity);
	}

	// The rows in view as the renderer publishes them (list_row): each hit box carries its row's place in the whole page.
	pbd::practice::mouse::layout publish(const pbd::practice::page_window& page)
	{
		pbd::practice::mouse::layout menu;
		menu.owner = {5, 0, 1, 1};
		menu.active = true;
		for (std::uint32_t i = 0; i < page.count; ++i)
			menu.rows[menu.row_count++] = {396, 160.f + 30 * static_cast<float>(i), 812, 28, page.first + i};
		pbd::practice::mouse::publish(menu);
		return menu;
	}

	// The player scrolls to the last row, points at each row in view in turn and clicks the one the pointer rests on.
	void every_row_under_the_pointer_is_the_one_clicked(std::uint32_t rows)
	{
		using namespace pbd::practice::mouse;
		for (std::uint32_t at = 0; at < pbd::game_overlay::max_rows; ++at)
		{
			auto page = laid_out(rows, rows - 1, {});
			auto menu = publish(page);
			const std::uint32_t aimed = page.first + at;
			const float y = 174.f + 30 * static_cast<float>(at);
			check(pointer(800, y, 1280, 720, false), "the pointer is on a row");
			const auto hover = take(menu.owner);
			check(hover && hover->kind == action::hover_row && hover->value == aimed, "the pointer highlights the row it is on");
			page = laid_out(rows, hover->value, page);
			menu = publish(page);
			check(pointer(800, y, 1280, 720, true), "the click is on a row");
			const auto click = take(menu.owner);
			check(click && click->kind == action::choose_row && click->value == aimed, "the click chooses the row the player pointed at");
		}
		pbd::practice::mouse::publish({});
	}
} // namespace

PBD_TEST(PbdPracticePointer, PointingAtAStageKeepsItUnderThePointer)
{
	every_row_under_the_pointer_is_the_one_clicked(pbd::practice::stage::row_count);
}

PBD_TEST(PbdPracticePointer, PointingAtADefenseRowKeepsItUnderThePointer)
{
	every_row_under_the_pointer_is_the_one_clicked(pbd::practice::practice_row_count(pbd::practice::training_mode::defense));
}

PBD_TEST(PbdPracticePointer, APageMovesOnlyAsFarAsTheSelectedRowNeeds)
{
	constexpr std::uint32_t capacity = pbd::game_overlay::max_rows;
	for (const std::uint32_t rows : {1u, 6u, capacity, capacity + 1, 18u, 35u})
	{
		pbd::practice::page_window page;
		for (std::uint32_t step = 0; step < 6 * rows; ++step)
		{
			const std::uint32_t selected = step < 2 * rows ? step % rows : step < 4 * rows ? (rows - 1 - step % rows) : (step * 7) % rows;
			page = laid_out(rows, selected, page);
			check(page.first + page.selected == selected && page.selected < page.count, "the selected row is in view");
			check(page.count == (rows < capacity ? rows : capacity) && page.first + page.count <= rows, "the page is full and ends with the last row");
		}
	}
}
