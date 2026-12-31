#include "pbd_test.h"
#include "failing_allocations.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_menu.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/core/replay/pbd_replay_set.h"

using pbd::test::check;
using pbd::test::check_bytes;

PBD_TEST(PbdReplayViewer, RoundFocusIndexesVisibleRowsOfThisMatch)
{
	using namespace pbd::replay_viewer;
	const std::vector<round_row> rows{{1, 1, 0}, {2, 1, 0}, {2, 3, 40}, {2, 4, 60}, {3, 1, 0}};
	const auto visible = visible_rounds(rows, 2);
	check(visible.size() == 3 && visible_focus(visible, 1) == 0 && visible_focus(visible, 2) == 0);
	context state;
	state.in_match = true;
	state.round_count = static_cast<std::uint32_t>(visible.size());
	state.round_focus = visible_focus(visible, 3);
	controller viewer;
	viewer.poll(0, state);
	check(viewer.poll(triangle, state).kind == command::pause);
	state.paused = true;
	viewer.poll(0, state);
	const auto selected = viewer.poll(cross, state);
	check(selected.kind == command::round && selected.value == 1 && visible[1].round == 3);
}

PBD_TEST(PbdReplayViewer, AFailedNameCopyKeepsTheReplayControls)
{
	using namespace pbd::replay_viewer;
	snapshot shown;
	shown.enabled = shown.paused = 1;
	shown.strip = {"0123456789abcdef", "0123456789abcdef"};
	shared_presentation shared;
	shared.store(shown);
	snapshot read;
	{
		pbd::test::failing_allocations fail;
		read = shared.load();
	}
	check(read.enabled && read.paused && (read.strip == shown.strip || !read.strip.drawn()));
	check(shared.load().strip == shown.strip);
	shared_presentation fresh;
	{
		pbd::test::failing_allocations fail;
		fresh.store(shown);
	}
	check(fresh.load().enabled && fresh.load().paused);
}

PBD_TEST(PbdReplayViewer, ActiveTakeControlAcceptsMouseBindingsExceptViewerClicks)
{
	using namespace pbd::replay_viewer;
	shared_presentation shared;
	snapshot view;
	check(!shared.blocks_mouse_binding(true));
	view.enabled = 1;
	shared.store(view);
	check(shared.blocks_mouse_binding(false));
	view.takeover = pbd::replay_takeover::phase::controlling;
	shared.store(view);
	check(!shared.blocks_mouse_binding(false) && shared.blocks_mouse_binding(true));
	for (auto* barrier : {&view.menu, &view.paused, &view.fast})
	{
		*barrier = 1;
		shared.store(view);
		check(shared.blocks_mouse_binding(false));
		*barrier = 0;
	}
}

PBD_TEST(PbdReplayViewer, UnwatchedRecordedRoundsAreSelectableInTheLocalMatch)
{
	using namespace pbd::replay_viewer;
	std::vector<round_row> rows{{1, 1, 510}};
	const auto frame = [](std::uint32_t round) -> std::optional<std::uint32_t>
	{
		return round <= 5 ? std::optional<std::uint32_t>((round - 1) * 2000) : std::nullopt;
	};
	include_recorded_rounds(rows, 0, frame);
	check(rows.size() == 1);
	include_recorded_rounds(rows, 1, frame);
	include_recorded_rounds(rows, 1, frame);
	check(rows.size() == 5 && rows.front().fight == 510);
	// Playback reaching a listed round puts its first fight frame there; a round the file has no start for joins the list in order.
	auto watched = rows;
	observe_round(watched, 1, 3, 4300);
	check(watched.size() == 5 && find_round(watched, 1, 3)->fight == 4300);
	watched.erase(watched.begin() + 1);
	observe_round(watched, 1, 2, 2320);
	observe_round(watched, 2, 1, 100);
	check(watched.size() == 6 && watched[1].fight == 2320 && watched[5].match == 2 && watched[5].fight == 100);
	check(!find_round(watched, 2, 2));
	for (std::uint32_t i = 0; i < rows.size(); ++i)
		check(rows[i].match == 1 && rows[i].round == i + 1 && rows[i].fight == (i ? i * 2000 : 510));
	controller list;
	context c{.in_match = true, .round_count = static_cast<std::uint32_t>(rows.size()), .fighting = true};
	list.poll(0, c);
	check(list.poll(triangle, c).kind == command::pause);
	c.paused = true;
	for (unsigned n = 0; n < 4; ++n)
	{
		list.poll(0, c);
		list.poll(down, c);
	}
	list.poll(0, c);
	const auto selected = list.poll(cross, c);
	check(selected.kind == command::round && selected.value == 4 && selected.resume);
	check(rows.back().match == 1 && rows.back().round == 5);
}

PBD_TEST(PbdReplayViewer, AGapInFightStepsCannotMoveAnObservedRoundStart)
{
	using namespace pbd::replay_viewer;
	std::vector<round_row> rows;
	const auto frame = [](std::uint32_t round) -> std::optional<std::uint32_t>
	{
		return round == 2 ? std::optional{2800u} : std::nullopt;
	};
	include_recorded_rounds(rows, 1, frame);
	observe_round(rows, 1, 2, 2947);
	observe_round(rows, 1, 3, 5561);
	include_recorded_rounds(rows, 1, frame);
	observe_round(rows, 1, 2, 3022);
	observe_round(rows, 1, 3, 5610);
	check(rows.size() == 2 && rows[0].fight == 2947 && rows[1].fight == 5561);
}

PBD_TEST(PbdReplayViewer, ABookmarkAsksTheLauncherForTheTakenMoment)
{
	check_bytes(pbd::replay_viewer::bookmark_request(4294967295u, 2, 4000000000u, 1, 10),
		"{\"type\":\"save_situation\",\"requestId\":4294967295,\"match\":2,\"frame\":4000000000,\"side\":1,\"seconds\":10}\n");
}

PBD_TEST(PbdReplayViewer, RoundListAndShouldersSeekTheSameRecordedFight)
{
	using namespace pbd::replay_viewer;
	using namespace pbd::replay_rewind;
	const std::array<std::uint32_t, 5> starts{140, 2947, 5561, 8143, 10905};
	std::vector<round_row> rows;
	include_recorded_rounds(rows, 1, [&](std::uint32_t round) -> std::optional<std::uint32_t>
		{
			return round <= starts.size() ? std::optional<std::uint32_t>(starts[round - 1]) : std::nullopt;
		});
	std::vector<point> checkpoints;
	for (const auto& row : rows)
		checkpoints.push_back({row.fight + 1000, row.match, row.fight, row.round, true});
	for (std::uint32_t round = 1; round <= rows.size(); ++round)
	{
		controller list, shoulder;
		context c{.in_match = true, .round_count = 5, .fighting = true, .round_focus = round - 1};
		list.poll(0, c);
		check(list.poll(triangle, c).kind == command::pause);
		c.paused = true;
		list.poll(0, c);
		const auto selected = list.poll(cross, c);
		check(selected.kind == command::round && selected.resume);
		check(selected.value == static_cast<std::int32_t>(round - 1));
		const auto& row = rows[round - 1];
		check(row.round == round);
		const auto pinned = round_choice(checkpoints, 1, row.round);
		check(pinned && checkpoints[*pinned].frame == row.fight);
		shoulder.poll(0, c);
		check(shoulder.poll(r1, c).kind == command::next_round);
		check(!round_forward_finished(1, round, 1, true, round, false));
		check(round_forward_finished(1, round, 1, true, round, true));
		shoulder.poll(0, c);
		check(shoulder.poll(l1, c).kind == command::previous_round);
		shoulder.barrier(l1);
		check(shoulder.poll(l1, c).kind == command::none);
		shoulder.poll(0, c);
		check(shoulder.poll(l1, c).kind == command::previous_round);
		check(previous_round_target(round + 1, true) == row.round);
	}
	check(!round_choice(checkpoints, 2, 1) && !round_choice(checkpoints, 1, 6));
}

PBD_TEST(PbdReplayViewer, RightClickUsesBackAndRejectsOldMenus)
{
	using namespace pbd::replay_viewer;
	controller by_pad, by_mouse;
	context c;
	by_pad.poll(0, c);
	by_pad.menu = by_mouse.menu = page::display;
	const auto expected = by_pad.poll(circle, c);
	const auto actual = by_mouse.pointer(pointer_back, c, 0);
	check(actual.kind == expected.kind && by_pad.menu == by_mouse.menu);
	pointer_surface surface;
	snapshot view;
	view.enabled = true;
	view.menu = static_cast<std::uint32_t>(page::display);
	view.match = 2;
	surface.publish(view, {}, 0);
	check(surface.back());
	check(surface.take(page::display, pbd::replay_takeover::phase::watching, 3) == pointer_discard);
	check(surface.back());
	check(surface.take(page::display, pbd::replay_takeover::phase::watching, 2) == pointer_back);
	check(surface.back());
	surface.clear();
	check(!surface.back());
	surface.publish(view, {}, 0);
	check(surface.take(page::display, pbd::replay_takeover::phase::watching, 2) == pointer_none);
	view.enabled = false;
	surface.publish(view, {}, 0);
	check(!surface.back());
	view.enabled = true;
	view.menu = static_cast<std::uint32_t>(page::none);
	surface.publish(view, {}, 0);
	check(!surface.back());
}

PBD_TEST(PbdReplayViewer, PublicCapturePreservesTheQualifiedMemoryPolicy)
{
	using namespace pbd::replay_capture;
	const auto pages = static_checkpoint_pages();
	check(!pages.empty());
	for (std::size_t i = 0; i < pages.size(); ++i)
		check(!(pages[i] & 4095) && (!i || pages[i - 1] < pages[i]));
	for (const char* takeover : {"", "fast", "1", "invalid"})
		for (const char* controls : {"0", "1"})
		{
			const auto find = [&](std::string_view key) -> const char*
			{
				return key == "PBD_REPLAY_CONTROLS" ? controls : key == "PBD_REPLAY_TAKEOVER" ? takeover :
				                                                                                nullptr;
			};
			check(requested(find) == (std::string_view(controls) == "1" && std::string_view(takeover) == "fast"));
		}
}

PBD_TEST(PbdReplayViewer, ATakenFighterReadsOnlyItsOwnController)
{
	using namespace pbd::replay_controls;
	// A second controller and keyboard shortcuts can control the replay without becoming the taken fighter's input.
	const std::array<std::uint16_t, 2> pads{0x1040, 0x4020};
	check(taken_word(0x50e4, pads, 1) == 0x1040);
	check(taken_word(0x50e4, pads, 2) == 0x4020);
	check(taken_word(0, pads, 1) == 0);
	check(taken_word(0xffff, pads, 0) == 0 && taken_word(0xffff, pads, 3) == 0);
}

PBD_TEST(PbdReplayViewer, TheReplaysButtonsNeverReachTheTakenFighter)
{
	using namespace pbd::replay_controls;
	namespace pad_bits = pbd::pad_bits;
	using pad_bits::circle, pad_bits::cross;
	constexpr std::uint16_t back = pad_bits::select;
	const std::array<std::uint16_t, 2> pads{back | cross, back | circle};
	check(taken_word(back | cross | circle, pads, 1) == 0);
	check(taken_word(back | cross | circle, pads, 2) == 0);
	check(taken_word(pad_bits::start | cross, {pad_bits::start | cross, 0}, 1) == cross);
}

PBD_TEST(PbdReplayViewer, PublicWatchControllerCanTakeEitherFighter)
{
	using namespace pbd::replay_controls;
	using pbd::pad_bits::cross, pbd::pad_bits::left;
	// Watch leaves the menu channel on port 1 and moves the configured live controller to port 2.
	const std::array<std::uint16_t, 2> pads{0, cross | left};
	for (std::uint32_t side : {1u, 2u})
	{
		check(taken_input_port(side, 2) == 2);
		check(taken_word(cross | left, pads, taken_input_port(side, 2)) == (cross | left));
		check(taken_word(pbd::pad_bits::select | cross, pads, taken_input_port(side, 2)) == 0);
		check(taken_input_port(side, 0) == side);
	}
	check(taken_input_port(0, 2) == 0 && taken_input_port(3, 2) == 0);
}

namespace
{
	using namespace pbd::replay_viewer;

	action press(controller& c, word held, const context& cx)
	{
		c.poll(0, cx);
		return c.poll(held, cx);
	}
} // namespace

PBD_TEST(PbdReplayViewer, TheArmedHelpNamesTheLengthOfTheTake)
{
	snapshot s;
	s.takeover = pbd::replay_takeover::phase::armed;
	s.fighting = true;
	for (const auto& [frames, text] : {std::pair{600u, "for 10 seconds."}, std::pair{900u, "for 15 seconds."}, std::pair{60u, "for 1 second."}})
	{
		s.frames_left = frames;
		const auto help = help_line(s, menu_layout(s));
		check(help.ends_with(text), help);
	}
	s.fighting = false;
	check(help_line(s, menu_layout(s)) == "You take control at Fight!");
}

PBD_TEST(PbdReplayViewer, SeeksEndAtTheirRoundOrFrame)
{
	check(previous_round_target(2, true) == 1 && previous_round_target(2, false) == 2 && previous_round_target(0, false) == 1);
	check(!seek_finished(2, 500, 1, false, 0));
	check(!seek_finished(2, 500, 2, true, 499));
	check(seek_finished(2, 500, 2, true, 500));
	check(seek_finished(2, 500, 2, false, 0));
	check(seek_finished(2, 500, 3, true, 0));
	check(!round_forward_finished(1, 4, 1, true, 3, false));
	check(round_forward_finished(1, 4, 1, false, 0, false)); // Final KO cannot fast-forward through the next match.
	check(round_forward_finished(1, 4, 2, true, 1, true));
	check(!round_forward_finished(2, 1, 1, false, 0, false)); // Initial skip still reaches the intended match.
	check(!round_forward_finished(1, 2, 1, true, 1, true));
	check(round_forward_finished(1, 2, 1, true, 2, true));
}

PBD_TEST(PbdReplayViewer, CrossHasNoJobWhileWatching)
{
	controller intro;
	context intro_context;
	// Cross stays free while watching; R1 moves on to the next round instead.
	check(press(intro, cross, intro_context).kind == command::none);
	intro_context.fighting = true;
	check(press(intro, cross, intro_context).kind == command::none);
}

PBD_TEST(PbdReplayViewer, AnArmedTakeoverStartsWithAFreshPressInTheFight)
{
	controller armed_intro;
	context armed_context{.in_match = true, .takeover = pbd::replay_takeover::phase::armed};
	check(press(armed_intro, cross, armed_context).kind == command::none);
	armed_context.fighting = true;
	check(armed_intro.poll(cross, armed_context).kind == command::none); // Held intro press cannot start the clock.
	check(press(armed_intro, cross, armed_context).kind == command::start_take);
}

PBD_TEST(PbdReplayViewer, OptionsOwnThePadUntilTheyClose)
{
	controller c;
	context cx{.in_match = true, .round_count = 3};
	// A replay opened while Circle is held cannot accidentally pause or confirm.
	check(c.poll(circle, cx).kind == command::none);
	check(c.poll(circle, cx).kind == command::none);
	check(press(c, circle, cx).kind == command::pause);
	check(c.poll(circle, cx).kind == command::none);
	// Opening Options takes ownership and requires a complete release, including stick directions.
	check(press(c, start, cx).kind == command::pause && c.menu == page::playback);
	cx.paused = true;
	check(c.poll(start | cross, cx).kind == command::none);
	check(c.poll(cross, cx).kind == command::none);
	check(press(c, down, cx).kind == command::none && c.choice == 1);
	// Resume, Take Control: Player 1 / Player 2, Playback Speed, Round Select, Display, Return to Launcher, Exit Game.
	press(c, down, cx);
	press(c, down, cx);
	check(c.choice == 3);
	press(c, cross, cx);
	check(c.menu == page::speed && c.choice == 2 && c.parent == page::playback);
	check(c.poll(cross | down, cx).kind == command::none && c.choice == 2);
	press(c, down, cx);
	check(c.choice == 3);
	const auto faster = press(c, cross, cx);
	// A picked speed goes back to the Options row that opened the list.
	check(faster.kind == command::speed && faster.value == 1 && c.menu == page::playback && c.choice == 3);
	check(press(c, circle, cx).kind == command::pause && c.menu == page::none);
	// Resume plays; Options closes the menu from any page.
	check(press(c, start, cx).kind == command::none && c.menu == page::playback);
	check(press(c, cross, cx).kind == command::pause && c.menu == page::none);
}

PBD_TEST(PbdReplayViewer, PagesGoBackToTheirOptionsRowAndTheLastRowsLeave)
{
	controller deep;
	context dx{.in_match = true, .round_count = 3, .fighting = true};
	check(press(deep, start, dx).kind == command::pause);
	dx.paused = true;
	for (unsigned n = 0; n < 5; ++n)
		press(deep, down, dx);
	press(deep, cross, dx);
	check(deep.menu == page::display && deep.parent == page::playback);
	check(press(deep, circle, dx).kind == command::none && deep.menu == page::playback && deep.choice == 5);
	press(deep, cross, dx);
	check(press(deep, start, dx).kind == command::pause && deep.menu == page::none && deep.parent == page::none);
	// The two leaving rows close the menu and ask for the launcher (1) or the game's end (2).
	press(deep, start, dx);
	press(deep, up, dx);
	const auto quit = press(deep, cross, dx);
	check(quit.kind == command::leave && quit.value == 2 && deep.menu == page::none);
	press(deep, start, dx);
	press(deep, up, dx);
	press(deep, up, dx);
	const auto launcher = press(deep, cross, dx);
	check(launcher.kind == command::leave && launcher.value == 1 && deep.menu == page::none);
}

PBD_TEST(PbdReplayViewer, TheRoundListOpensOnTheCurrentRound)
{
	// Triangle (Switch Rounds) opens the round list on the current round; a pick from a playing replay plays on.
	controller list;
	context lx{.in_match = true, .round_count = 3, .fighting = true, .round_focus = 2};
	check(press(list, triangle, lx).kind == command::pause && list.menu == page::rounds && list.choice == 2);
	lx.paused = true;
	press(list, up, lx);
	const auto picked = press(list, cross, lx);
	check(picked.kind == command::round && picked.value == 1 && picked.resume && list.menu == page::none);
	check(press(list, triangle, lx).kind == command::none && list.menu == page::rounds);
	const auto still = press(list, cross, lx);
	check(still.kind == command::round && still.value == 2 && !still.resume);
	check(press(list, triangle, lx).kind == command::none);
	check(press(list, circle, lx).kind == command::none && list.menu == page::none);
}

PBD_TEST(PbdReplayViewer, TheDisplayMenuAndTheReplayButtons)
{
	controller c;
	context cx{.paused = true, .in_match = true, .round_count = 3};
	press(c, pbd::replay_viewer::select, cx);
	check(c.menu == page::display);
	press(c, cross, cx);
	check(c.history_sides[0]);
	press(c, down, cx);
	press(c, cross, cx);
	check(!c.frame_panel);
	press(c, circle, cx);
	check(c.menu == page::none);
	// The replay buttons: Left / Right rewind and fast forward, L1 / R1 the previous / next round, L3 / R3 take a side.
	check(press(c, right, cx).kind == command::seek_forward);
	check(press(c, left, cx).kind == command::seek_back);
	check(press(c, l1, cx).kind == command::previous_round);
	check(press(c, r1, cx).kind == command::next_round);
	check(press(c, l3, cx).kind == command::take_over && press(c, l3, cx).value == 1);
	check(press(c, r3, cx).kind == command::take_over && press(c, r3, cx).value == 2);
}

PBD_TEST(PbdReplayViewer, AHeldDirectionRepeats)
{
	// A held direction repeats after the delay, then at the interval; a second direction or a release stops it.
	controller held;
	context clock{.in_match = true, .round_count = 3, .fighting = true, .now_ms = 1000};
	held.poll(0, clock);
	check(held.poll(left, clock).kind == command::seek_back);
	clock.now_ms = 1000 + pbd::replay_rewind::repeat_delay_ms - 1;
	check(held.poll(left, clock).kind == command::none);
	clock.now_ms = 1000 + pbd::replay_rewind::repeat_delay_ms;
	check(held.poll(left, clock).kind == command::seek_back);
	clock.now_ms += pbd::replay_rewind::repeat_interval_ms;
	check(held.poll(left, clock).kind == command::seek_back);
	clock.now_ms += pbd::replay_rewind::repeat_interval_ms;
	check(held.poll(left | right, clock).kind == command::seek_forward); // the fresh Right acts once
	clock.now_ms += 10 * pbd::replay_rewind::repeat_interval_ms;
	check(held.poll(left | right, clock).kind == command::none);
	check(held.poll(0, clock).kind == command::none);
}

PBD_TEST(PbdReplayViewer, ARoundIsPickedAndAPausedReplayStepsByFrame)
{
	controller c;
	context cx{.paused = true, .in_match = true, .round_count = 3};
	c.menu = page::rounds;
	c.choice = 0;
	const auto chosen = press(c, cross, cx);
	check(chosen.kind == command::round && chosen.value == 0 && c.menu == page::none);
	snapshot listed;
	listed.menu = static_cast<std::uint32_t>(page::rounds);
	listed.count = 1;
	listed.rounds[0] = 1;
	const auto rounds_view = menu_layout(listed);
	check(rounds_view.kind == menu_view::shape::list && rounds_view.count == 1);
	c.menu = page::none;
	check(press(c, r2, cx).kind == command::step);
	check(press(c, l2, cx).kind == command::step_back);
	cx.paused = false;
	check(press(c, l2, cx).kind == command::speed);
}

PBD_TEST(PbdReplayViewer, EachSideHasItsOwnCommandHistory)
{
	// Display: P1 / P2 Command History (both Off at first) and Frame Data; a menu confirm never leaks into the game.
	controller per_side;
	context display_context{.paused = true, .in_match = true, .round_count = 3, .fighting = true};
	constexpr std::array<bool, 2> neither{false, false}, left_side{true, false};
	check(per_side.history_sides == neither);
	press(per_side, pbd::replay_viewer::select, display_context);
	check(per_side.poll(pbd::replay_viewer::select | cross, display_context).game == 0 && per_side.history_sides == neither);
	check(press(per_side, cross, display_context).game == 0 && per_side.history_sides == left_side);
	press(per_side, down, display_context);
	check(per_side.choice == 1 && press(per_side, cross, display_context).game == 0);
	check(per_side.history_sides[1]);
	check(per_side.poll(cross, display_context).game == 0 && per_side.history_sides[1]);
	press(per_side, cross, display_context);
	press(per_side, up, display_context);
	press(per_side, cross, display_context);
	check(per_side.history_sides == neither);
	// Frame Data toggles both players' panels; three rows wrap; Circle closes a page Select opened.
	press(per_side, down, display_context);
	press(per_side, down, display_context);
	check(per_side.choice == 2 && press(per_side, cross, display_context).kind == command::none && per_side.frame_panel);
	press(per_side, cross, display_context);
	check(!per_side.frame_panel);
	press(per_side, down, display_context);
	check(per_side.choice == 0);
	check(press(per_side, circle, display_context).kind == command::none && per_side.menu == page::none);
}

PBD_TEST(PbdReplayViewer, DisplayChoicesReachTheRendererForEachSide)
{
	for (const bool p1 : {false, true})
		for (const bool p2 : {false, true})
		{
			snapshot mapped;
			mapped.fighting = mapped.frame_panel = true;
			mapped.history_shown = {p1, p2};
			mapped.menu = static_cast<std::uint32_t>(page::display);
			mapped.choice = 1;
			mapped.history[0][0] = {static_cast<word>(right | cross), 7};
			mapped.history[1][0] = {static_cast<word>(left | circle), 11};
			mapped.fighters[0].startup = 13;
			mapped.fighters[0].on_block = -8;
			mapped.fighters[1].startup = 17;
			mapped.fighters[1].on_hit = 4;
			presentation.store(mapped);
			const auto received = presentation.load();
			check(received.fighters[0].startup == 13u && received.fighters[0].on_block == -8);
			check(received.fighters[1].startup == 17u && received.fighters[1].on_hit == 4);
			check(received.fighting && received.frame_panel && received.history_shown == mapped.history_shown);
			check(received.history[0][0].input == (right | cross) && received.history[0][0].held == 7);
			check(received.history[1][0].input == (left | circle) && received.history[1][0].held == 11);
			const auto layout = menu_layout(received);
			check(layout.kind == menu_view::shape::list && layout.count == 3 && layout.focus == 1);
			check(layout.rows[0].value == (p1 ? "On" : "Off") && layout.rows[1].value == (p2 ? "On" : "Off") && layout.rows[2].value == "On",
				"each row says whether its display is shown");
		}
}

PBD_TEST(PbdReplayViewer, TheMenuAndTheStickClickAskForTheSameTakeover)
{
	// Take Control from Options asks for the same side as the stick click, from a paused and from a running replay.
	for (const bool paused : {false, true})
		for (const bool right_side : {false, true})
		{
			controller menu_controller;
			context menu_context{.paused = paused, .in_match = true, .round_count = 3, .fighting = true};
			check(press(menu_controller, start, menu_context).kind == (paused ? command::none : command::pause));
			menu_context.paused = true;
			for (unsigned n = 0; n < (right_side ? 2u : 1u); ++n)
				press(menu_controller, down, menu_context);
			const auto ask = press(menu_controller, cross, menu_context);
			check(ask.kind == command::take_over && ask.value == (right_side ? 2 : 1) && menu_controller.menu == page::none);
			check(ask.resume == !paused, "A refused take would leave the Options pause behind or lose the player's own pause");
			controller direct_controller;
			menu_context.paused = paused;
			const auto direct = press(direct_controller, right_side ? r3 : l3, menu_context);
			check(direct.kind == ask.kind && direct.value == ask.value && !direct.resume);
		}
}

PBD_TEST(PbdReplayViewer, ATakeoverStartsPausesRetriesAndReturns)
{
	// The confirm that armed control owns Cross until release. The fresh first fight input reaches the game exactly once.
	controller c;
	context cx{.paused = true, .in_match = true, .round_count = 3};
	c.poll(0, cx);
	cx.takeover = pbd::replay_takeover::phase::armed;
	check(c.poll(cross, cx).kind == command::none);
	check(c.poll(cross | right, cx).game == 0);
	cx.fighting = true;
	const auto take = press(c, cross | right, cx);
	check(take.kind == command::start_take && take.game == (cross | right));
	// The native start_takeover handler resumes before publishing the active controller context.
	cx.paused = false;
	cx.takeover = pbd::replay_takeover::phase::controlling;
	check(c.poll(cross | right, cx).game == (cross | right));
	check(press(c, pbd::replay_viewer::select | right | cross, cx).kind == command::retry && c.poll(pbd::replay_viewer::select | right | cross, cx).game == 0);
	check(press(c, pbd::replay_viewer::select | circle, cx).kind == command::return_replay);
	check(press(c, start, cx).kind == command::pause && c.menu == page::takeover_options);
	cx.paused = true;
	check(c.poll(start | cross, cx).game == 0 && c.poll(cross, cx).game == 0);
	check(press(c, circle, cx).kind == command::pause && c.menu == page::none);
	cx.paused = false;
	check(c.poll(circle, cx).game == 0);
	check(press(c, right, cx).game == right);
	press(c, pbd::replay_viewer::select | right, cx);
	check(c.poll(right, cx).game == 0 && c.poll(right, cx).game == 0);
	check(press(c, cross, cx).game == cross);
	// Time-up opening on a held attack never chooses Retry; Bookmark cannot claim a Practice snapshot.
	cx.takeover = pbd::replay_takeover::phase::end_prompt;
	check(c.poll(cross, cx).kind == command::none);
	press(c, down, cx);
	press(c, down, cx);
	check(press(c, cross, cx).kind == command::bookmark);
}

PBD_TEST(PbdReplayViewer, TheEndPromptIsADialogThatCircleAnswers)
{
	snapshot s;
	s.takeover = pbd::replay_takeover::phase::end_prompt;
	s.take_choice = 2;
	const auto prompt_view = menu_layout(s);
	check(prompt_view.kind == menu_view::shape::dialog && prompt_view.count == 3 && prompt_view.focus == 2);
	check(prompt_view.count == 3);
	s.fast = 1;
	check(menu_layout(s).kind == menu_view::shape::none);
	controller c;
	context cx{.in_match = true, .takeover = pbd::replay_takeover::phase::end_prompt, .round_count = 3, .fighting = true};
	c.poll(0, cx);
	c.barrier(cross);
	check(c.poll(cross, cx).game == 0);
	check(press(c, circle, cx).kind == command::return_replay);
	// Leave wins when multiple buttons are held, including while controlling the fighter.
	cx.takeover = pbd::replay_takeover::phase::controlling;
	check(press(c, start | pbd::replay_viewer::select | cross, cx).kind == command::none && c.poll(start | pbd::replay_viewer::select | cross, cx).game == 0);
}

PBD_TEST(PbdReplayViewer, OptionsOwnTheInputDuringATakeover)
{
	// Armed/active Options and nested Display preserve ownership and the earlier pause state.
	// Retry/Return stay unavailable while armed because no first-fight-input anchor exists yet.
	for (const auto state : {pbd::replay_takeover::phase::armed, pbd::replay_takeover::phase::controlling})
		for (const bool paused : {false, true})
			for (const bool fighting : {false, true})
			{
				controller trial;
				context trial_context{.paused = paused, .in_match = true, .takeover = state, .round_count = 3, .fighting = fighting};
				trial.poll(0, trial_context);
				const auto opened = trial.poll(start | cross | right, trial_context);
				check(opened.kind == (paused ? command::none : command::pause) && opened.game == 0);
				check(trial.menu == page::takeover_options && trial.menu_was_paused == paused);
				trial_context.paused = true;
				check(trial.poll(cross | right, trial_context).game == 0);
				check(trial.poll(cross, trial_context).game == 0 && trial.choice == 0);
				for (unsigned n = 0; n < 20; ++n)
					check(trial.poll(cross, trial_context).game == 0 && trial.choice == 0);
				// Resume, (Try Again, Return to Replay,) Display, Return to Launcher, Exit Game.
				const unsigned display_row = state == pbd::replay_takeover::phase::controlling ? 3u : 1u;
				for (unsigned n = 0; n < display_row; ++n)
					check(press(trial, down, trial_context).game == 0);
				check(trial.choice == display_row);
				check(press(trial, cross, trial_context).game == 0 && trial.menu == page::display);
				check(trial.poll(cross | right, trial_context).game == 0 && !trial.history_sides[0]);
				check(press(trial, cross, trial_context).game == 0 && trial.history_sides[0]);
				check(press(trial, circle, trial_context).kind == command::none && trial.menu == page::takeover_options &&
					  trial.choice == display_row);
				const auto closed = press(trial, circle, trial_context);
				check(closed.kind == (paused ? command::none : command::pause) && closed.game == 0);
				check(trial.menu == page::none && trial.menu_was_paused == paused);
				trial_context.paused = paused;
				check(trial.poll(circle | cross, trial_context).game == 0);
				const auto fight = press(trial, circle | right, trial_context);
				if (state == pbd::replay_takeover::phase::controlling)
					check(fight.kind == command::none && fight.game == (circle | right));
				else if (fighting)
					check(fight.kind == command::start_take && fight.game == (circle | right));
				else
					check(fight.kind == command::none && fight.game == 0);

				snapshot options_view;
				options_view.takeover = state;
				options_view.menu = static_cast<unsigned>(page::takeover_options);
				const auto layout = options_for(page::takeover_options, state);
				bool has_display = false, has_resume = false, has_try = false, has_return = false, has_round = false;
				bool has_launcher = false, has_quit = false;
				for (std::uint32_t i = 0; i < layout.count; ++i)
				{
					const auto row = layout.rows[i];
					has_display |= row == option::display;
					has_resume |= row == option::resume;
					has_try |= row == option::retry;
					has_return |= row == option::return_replay;
					has_round |= row == option::rounds;
					has_launcher |= row == option::launcher;
					has_quit |= row == option::quit;
				}
				check(has_display && has_resume && has_try == (state == pbd::replay_takeover::phase::controlling) &&
					  has_return == (state == pbd::replay_takeover::phase::controlling) && !has_round);
				check(has_launcher && has_quit && layout.count == (state == pbd::replay_takeover::phase::controlling ? 6u : 4u));
				const auto bar = prompts(options_view, menu_layout(options_view));
				bool move = false, back = false;
				for (std::uint32_t i = 0; i < bar.count; ++i)
				{
					move |= bar.items[i].keys == "{dpad:ud}";
					back |= bar.items[i].pointer == pointer_options;
				}
				check(move && back);
			}
}

PBD_TEST(PbdReplayViewer, TakeoverOptionsIgnoreTheReplayButtons)
{
	// Only trial-safe rows are navigable; gameplay shoulders cannot seek, step or change speed inside the menu.
	for (const auto state : {pbd::replay_takeover::phase::armed, pbd::replay_takeover::phase::controlling})
	{
		controller trial;
		context tx{.in_match = true, .takeover = state, .fighting = true};
		press(trial, start, tx);
		tx.paused = true;
		press(trial, up, tx);
		check(trial.choice == (state == pbd::replay_takeover::phase::controlling ? 5u : 3u));
		press(trial, down, tx);
		check(trial.choice == 0);
		for (const auto button : {l1, r1, l2, r2, left, right})
		{
			const auto ignored = press(trial, button, tx);
			check(ignored.kind == command::none && ignored.game == 0 && trial.choice == 0);
		}
	}
}

PBD_TEST(PbdReplayViewer, ClosingTakeoverOptionsRestoresThePause)
{
	// Back/START restore pause; explicit Resume may deliberately resume a trial that was paused.
	for (const auto state : {pbd::replay_takeover::phase::armed, pbd::replay_takeover::phase::controlling})
		for (const bool paused : {false, true})
		{
			for (const auto close : {circle, start})
			{
				controller trial;
				context tx{.paused = paused, .in_match = true, .takeover = state, .fighting = true};
				press(trial, start, tx);
				tx.paused = true;
				const auto closed = press(trial, close, tx);
				check(closed.kind == (paused ? command::none : command::pause) && closed.game == 0 && trial.menu == page::none);
				check(trial.poll(close | right, tx).game == 0);
			}
			controller trial;
			context tx{.paused = paused, .in_match = true, .takeover = state, .fighting = true};
			press(trial, start, tx);
			tx.paused = true;
			check(press(trial, cross, tx).kind == command::pause && trial.menu == page::none); // Explicit Play.
			check(trial.poll(cross, tx).game == 0);
		}
}

PBD_TEST(PbdReplayViewer, ASelectTapOpensDisplayOnlyOnItsRelease)
{
	// SELECT taps open Display only on complete release. Chords and cancelled taps never open it or leak input.
	for (const auto state : {pbd::replay_takeover::phase::armed, pbd::replay_takeover::phase::controlling})
		for (const bool paused : {false, true})
		{
			controller trial;
			context tx{.paused = paused, .in_match = true, .takeover = state, .fighting = true};
			trial.poll(0, tx);
			check(trial.poll(pbd::replay_viewer::select, tx).kind == command::none && trial.menu == page::none);
			for (unsigned n = 0; n < 20; ++n)
				check(trial.poll(pbd::replay_viewer::select, tx).game == 0 && trial.menu == page::none);
			const auto display = trial.poll(0, tx);
			check(display.kind == (paused ? command::none : command::pause) && trial.menu == page::display);
			tx.paused = true;
			check(press(trial, circle, tx).kind == (paused ? command::none : command::pause));
			trial.poll(0, tx);
			tx.paused = paused;
			check(trial.poll(pbd::replay_viewer::select, tx).game == 0);
			check(trial.poll(pbd::replay_viewer::select | right, tx).game == 0);
			check(trial.poll(right, tx).game == 0 && trial.menu == page::none);
			check(trial.poll(right | cross, tx).game == 0);
			const auto fresh = press(trial, cross, tx);
			check(fresh.kind == (state == pbd::replay_takeover::phase::armed ? command::start_take : command::none) && fresh.game == cross);
			for (const auto button : {cross, circle})
			{
				const auto chord = press(trial, pbd::replay_viewer::select | button | right, tx);
				check(chord.kind == (state == pbd::replay_takeover::phase::armed ? command::none : button == cross ? command::retry :
																													 command::return_replay));
				check(chord.game == 0 && trial.menu == page::none);
				check(trial.poll(0, tx).game == 0 && trial.menu == page::none);
			}
			check(press(trial, start | pbd::replay_viewer::select | cross, tx).game == 0 && trial.menu == page::none);
			check(trial.poll(cross, tx).game == 0 && trial.poll(cross, tx).game == 0);
			check(trial.poll(0, tx).game == 0 && trial.menu == page::none);
		}
}

PBD_TEST(PbdReplayViewer, RetryAndReturnFromTheMenuNeverReachTheFighter)
{
	// Active menu retry/return use the same native restore commands; held confirms cannot become fighter input.
	for (const bool retry : {false, true})
	{
		controller trial;
		context tx{.in_match = true, .takeover = pbd::replay_takeover::phase::controlling, .fighting = true};
		press(trial, start, tx);
		tx.paused = true;
		for (unsigned n = 0; n < (retry ? 1u : 2u); ++n)
			press(trial, down, tx);
		const auto answer = press(trial, cross | right, tx);
		check(answer.kind == (retry ? command::retry : command::return_replay) && answer.game == 0 && trial.menu == page::none);
		check(trial.poll(cross | right, tx).game == 0);
	}
}

PBD_TEST(PbdReplayViewer, ATakeoverEndsAtItsDeadlineOrAfterTheFight)
{
	check(!takeover_finished(1599, 1600, true, 1598, 1000));
	check(takeover_finished(1600, 1600, true, 1599, 1000));
	check(takeover_finished(1601, 1600, true, 1600, 1000));
	check(!takeover_finished(1207, 1600, false, 1200, 1000));
	check(takeover_finished(1208, 1600, false, 1200, 1000));
	check(!takeover_finished(1208, 1600, false, 998, 1000));
	// Taken on the first boundary after the round's last fight frame.
	check(!takeover_finished(1006, 1600, false, 999, 1000));
	check(takeover_finished(1007, 1600, false, 999, 1000));
	check(!takeover_finished(1199, 1600, false, 1200, 1000));
}

PBD_TEST(PbdReplayViewer, APromptClosesAnyOpenMenu)
{
	// A completed 600-frame budget preempts any menu. Holding a menu below the deadline consumes no wall-clock budget.
	for (const auto menu : {page::takeover_options, page::display})
	{
		controller trial;
		context tx{.in_match = true, .takeover = pbd::replay_takeover::phase::controlling, .fighting = true};
		trial.poll(0, tx);
		trial.open(menu, start | cross, false);
		tx.paused = true;
		for (unsigned n = 0; n < 400; ++n)
		{
			check(trial.poll(start | cross, tx).game == 0);
			check(!takeover_finished(1500, 1600, true, 1499, 1000));
		}
		tx.takeover = pbd::replay_takeover::phase::end_prompt;
		check(trial.poll(cross, tx).kind == command::none && trial.menu == page::none);
		check(trial.poll(cross | right, tx).kind == command::none && trial.poll(cross, tx).game == 0);
		check(press(trial, cross, tx).kind == command::retry);
	}
}

PBD_TEST(PbdReplayViewer, EveryDisplayRowIsReachableDuringATakeover)
{
	// Combined navigation keeps all 3 Display rows reachable from either 4/6-row trial menu.
	for (const auto state : {pbd::replay_takeover::phase::armed, pbd::replay_takeover::phase::controlling})
	{
		controller trial;
		context tx{.in_match = true, .takeover = state, .fighting = true};
		press(trial, start, tx);
		tx.paused = true;
		for (unsigned n = 0; n < (state == pbd::replay_takeover::phase::controlling ? 6u : 4u); ++n)
			press(trial, down, tx);
		check(trial.choice == 0 && trial.menu == page::takeover_options);
		for (unsigned n = 0; n < (state == pbd::replay_takeover::phase::controlling ? 3u : 1u); ++n)
			press(trial, down, tx);
		press(trial, cross, tx);
		check(trial.menu == page::display);
		press(trial, down, tx);
		press(trial, down, tx);
		check(trial.choice == 2);
		press(trial, down, tx);
		check(trial.choice == 0);
		press(trial, cross, tx);
		check(trial.history_sides[0] && !trial.history_sides[1]);
	}
}

PBD_TEST(PbdReplayViewer, CommandHistoriesKeepTheirRowsThroughPublication)
{
	command_history history;
	history.update(10, cross);
	history.update(10, cross);
	history.update(11, cross);
	check(history.rows[0].held == 2);
	history.update(12, circle);
	check(history.rows[1].input == cross && history.rows[1].held == 2);
	history.update(12, right);
	check(history.rows[0].input == right && history.rows[0].held == 1 && !history.rows[1].held);
	history.update(5, right);
	check(history.rows[0].input == right && history.rows[1].held == 0);
	snapshot s;
	s.enabled = 1;
	s.frame_panel = true;
	s.history[0] = history.rows;
	s.count = 1;
	s.rounds[0] = 4;
	presentation.store(s);
	const auto loaded = presentation.load();
	check(loaded.history[0][0].input == right && loaded.frame_panel && loaded.rounds[0] == 4);
	// Sixteen rows survive publication, the same depth as the Practice history.
	for (unsigned n = 0; n < 20; ++n)
		history.update(20 + n, (n & 1) ? cross : circle);
	check(history.rows[history_rows - 1].held == 1 && history.rows[history_rows - 1].input == circle);
	s.history[1] = history.rows;
	presentation.store(s);
	check(presentation.load().history[1][history_rows - 1].held == 1);
}

PBD_TEST(PbdReplayViewer, TheControlBarNamesTheButtonsOfItsState)
{
	snapshot s;
	s.enabled = 1;
	const auto playing = prompts(s, menu_layout(s));
	check(playing.count > 0 && playing.items[0].keys == "{circle}");
	bool options_prompt = false, view_prompt = false;
	for (std::uint32_t i = 0; i < playing.count; ++i)
	{
		options_prompt |= playing.items[i].pointer == pointer_options;
		view_prompt |= playing.items[i].pointer == pointer_view && playing.items[i].keys == "{dpad:u}";
	}
	check(options_prompt && view_prompt);
	// The control bar's order: HUD straight after Pause/Play. The bar holds eight entries, so the leave hold (also Return to
	// Launcher in the menu) is not among them.
	{
		const std::array<std::string_view, 8> keys{"{circle}", "{dpad:u}", "{l3}/{r3}", "{triangle}", "{l1}/{r1}", "{l2}/{r2}", "{start}", "{dpad:lr}"};
		check(playing.count == keys.size());
		for (std::size_t i = 0; i < keys.size(); ++i)
			check(playing.items[i].keys == keys[i]);
		check(playing.items[1].label == "HUD" && playing.items[2].label == "Take control");
		snapshot paused_view = s;
		paused_view.paused = 1;
		const auto paused_bar = prompts(paused_view, menu_layout(paused_view));
		check(paused_bar.items[5].keys == "{l2}/{r2}" && paused_bar.items[5].label == "Prev/Next Frame");
		snapshot control_view = s;
		control_view.takeover = pbd::replay_takeover::phase::controlling;
		const auto in_control = prompts(control_view, menu_layout(control_view));
		check(in_control.items[0].keys == "{start}" && in_control.items[1].keys == "{select}+{cross}" && in_control.items[2].keys == "{select}+{circle}");
	}
	s.takeover = pbd::replay_takeover::phase::end_prompt;
	check(prompts(s, menu_layout(s)).items[0].keys == "{cross}");
}

PBD_TEST(PbdReplayViewer, ClicksUseTheSameMenuActionsAsThePad)
{
	controller mouse;
	context mx{.in_match = true, .round_count = 4, .fighting = true};
	check(mouse.pointer(pointer_options, mx, 0).kind == command::pause && mouse.menu == page::playback);
	mx.paused = true;
	check(mouse.pointer(4, mx, cross).kind == command::none && mouse.menu == page::rounds); // Round Select opens its list
	check(mouse.poll(cross, mx).kind == command::none && mouse.poll(cross, mx).game == 0);
	mouse.poll(0, mx);
	mouse.pointer(pointer_options, mx, 0); // Back: from the list to its Options row.
	check(mouse.menu == page::playback && mouse.choice == 4);
	check(mouse.pointer(3, mx, 0).kind == command::none && mouse.menu == page::speed);
	for (unsigned speed = 0; speed < 5; ++speed)
	{
		const auto a = mouse.pointer(speed, mx, 0);
		check(a.kind == command::speed && a.value == static_cast<int>(speed) - 2 && a.game == 0 && mouse.menu == page::playback);
		mouse.pointer(3, mx, 0);
	}
	mouse.pointer(pointer_options, mx, 0); // Back from the speeds to the Options menu.
	check(mouse.menu == page::playback);
	check(mouse.pointer(7, mx, 0).kind == command::leave && mouse.menu == page::none);
	mouse.pointer(pointer_options, mx, 0);
	const auto taken = mouse.pointer(2, mx, 0);
	check(taken.kind == command::take_over && taken.value == 2 && mouse.menu == page::none);
	mx.takeover = pbd::replay_takeover::phase::armed;
	check(mouse.poll(cross, mx).kind == command::none); // The mouse confirm cannot become the first fight input.
	mx.takeover = pbd::replay_takeover::phase::controlling;
	check(mouse.pointer(pointer_options, mx, cross).kind == command::none && mouse.menu == page::takeover_options);
	check(mouse.pointer(1, mx, cross).kind == command::retry);
	check(mouse.pointer(pointer_options, mx, 0).kind == command::none);
	check(mouse.pointer(2, mx, 0).kind == command::return_replay);
	check(mouse.pointer(pointer_options, mx, 0).kind == command::none);
	const auto launcher = mouse.pointer(4, mx, 0);
	check(launcher.kind == command::leave && launcher.value == 1 && mouse.menu == page::none);
	mx.takeover = pbd::replay_takeover::phase::end_prompt;
	check(mouse.pointer(0, mx, cross).kind == command::retry);
	check(mouse.pointer(1, mx, cross).kind == command::return_replay);
	check(mouse.pointer(pointer_exit, mx, cross).kind == command::exit);
	check(mouse.poll(cross, mx).game == 0);
}

PBD_TEST(PbdReplayViewer, ClicksHitTheDrawnTargetsAtEveryScale)
{
	pointer_surface surface;
	snapshot shown;
	shown.enabled = 1;
	shown.match = 2;
	shown.menu = static_cast<unsigned>(page::playback);
	std::array<pointer_rectangle, 12> rects{};
	rects[0] = {100, 200, 300, 24, 1};
	rects[1] = {0, 600, 100, 30, pointer_exit};
	surface.publish(shown, rects, 2);
	check(surface.hit(100, 200) == 1 && surface.hit(399, 223) == 1 && surface.hit(400, 200) == pointer_none);
	check(surface.press(101, 201) && !surface.press(10, 610)); // A pending click is never replaced by Exit.
	check(surface.take(page::playback, pbd::replay_takeover::phase::watching, 2) == 1 &&
		  surface.take(page::playback, pbd::replay_takeover::phase::watching, 2) == pointer_none);
	check(surface.press(101, 201) && surface.take(page::speed, pbd::replay_takeover::phase::watching, 2) == pointer_discard);
	check(surface.press(101, 201) && surface.take(page::playback, pbd::replay_takeover::phase::end_prompt, 2) == pointer_discard);
	check(surface.press(101, 201) && surface.take(page::playback, pbd::replay_takeover::phase::watching, 3) == pointer_discard);
	check(surface.press(800, 500) &&
		  surface.take(page::playback, pbd::replay_takeover::phase::watching, 2) == pointer_discard); // Outside clicks cannot become game input.
	check(surface.press(10, 610) && surface.take(page::playback, pbd::replay_takeover::phase::watching, 2) == pointer_exit);
	check(surface.press(101, 201));
	surface.clear();
	check(surface.take(page::playback, pbd::replay_takeover::phase::watching, 2) == pointer_none && surface.hit(101, 201) == pointer_none);
	// Identical drawn targets remain clickable with letterboxing and 125/150/175% physical scaling.
	for (const auto scale : {1.f, 1.25f, 1.5f, 1.75f})
	{
		const pointer_rectangle viewport{static_cast<int>(100 * scale), static_cast<int>(50 * scale),
			static_cast<int>(1280 * scale), static_cast<int>(720 * scale)};
		const auto target = pointer_coordinates(201 * scale, 251 * scale, viewport);
		surface.publish(shown, rects, 2);
		check(surface.press(target.x, target.y) && surface.take(page::playback, pbd::replay_takeover::phase::watching, 2) == 1);
		const auto black_bar = pointer_coordinates(50 * scale, 251 * scale, viewport);
		check(surface.press(black_bar.x, black_bar.y) && surface.take(page::playback, pbd::replay_takeover::phase::watching, 2) == pointer_discard);
	}
	const auto empty = pointer_coordinates(0, 0, {});
	check(empty.x < 0 && empty.y < 0);
}

PBD_TEST(PbdReplayViewer, TakeoverPromptUsesDeadlineAndFightTail)
{
	check(!takeover_prompt_due(pbd::replay_takeover::phase::armed, 1600, 1600, true, 1599, 1000));
	check(!takeover_prompt_due(pbd::replay_takeover::phase::end_prompt, 1600, 1600, true, 1599, 1000));
	check(!takeover_prompt_due(pbd::replay_takeover::phase::controlling, 1599, 1600, true, 1598, 1000));
	check(takeover_prompt_due(pbd::replay_takeover::phase::controlling, 1600, 1600, true, 1599, 1000));
	check(!takeover_prompt_due(pbd::replay_takeover::phase::controlling, 1507, 1600, false, 1500, 1000));
	check(takeover_prompt_due(pbd::replay_takeover::phase::controlling, 1508, 1600, false, 1500, 1000));
	check(!takeover_prompt_due(pbd::replay_takeover::phase::controlling, 1508, 1600, false, 998, 1000));
	check(takeover_prompt_due(pbd::replay_takeover::phase::controlling, 1508, 1600, false, 999, 1000));
}

// A stick click the player gave an action: watching, it still takes control (the viewer reads the button itself); a taken
// fighter's click is that action, but the click that took control is no fight input until it is let go.
PBD_TEST(PbdReplayViewer, StickClickWithAnActionFightsOnceControlIsTaken)
{
	using namespace pbd::replay_viewer;
	controller c;
	context watching{.in_match = true, .round_count = 3, .fighting = true};
	watching.clicks = r3;
	c.poll(0, watching);
	const auto taken = c.poll(r3, watching);
	check(taken.kind == command::take_over && taken.value == 2 && taken.game == 0);
	context fighting = watching;
	fighting.takeover = pbd::replay_takeover::phase::controlling;
	check(c.poll(r3, fighting).game == 0 && c.poll(r3 | right, fighting).game == right);
	check(c.poll(0, fighting).game == 0);
	check(c.poll(r3 | cross, fighting).game == (r3 | cross));
	check(c.poll(l3, fighting).game == 0);
}

// The HUD button is D-pad Up alone: the host word folds the left stick into the directions, so its Up is no HUD press.
PBD_TEST(PbdReplayViewer, HudButtonIsDpadUpAloneWhileWatchingOrPaused)
{
	using namespace pbd::replay_viewer;
	controller c;
	context stick{.in_match = true, .round_count = 3, .fighting = true};
	context dpad = stick;
	dpad.hud = true;
	c.poll(0, stick);
	check(c.poll(up, stick).kind == command::none);
	check(c.poll(0, stick).kind == command::none);
	const auto cycled = c.poll(up, dpad);
	check(cycled.kind == command::cycle_view && cycled.value == 0 && cycled.game == 0 && !cycled.resume);
	// Held, it changes the view once.
	check(c.poll(up, dpad).kind == command::none);
	check(c.poll(0, stick).kind == command::none);
	// Paused as well; the view changes no pause, speed, take or menu state.
	context paused = dpad;
	paused.paused = true;
	paused.speed = -2;
	const auto still = c.poll(up, paused);
	check(still.kind == command::cycle_view && still.game == 0 && !still.resume);
	check(c.menu == page::none && c.take_choice == 0 && c.choice == 0 && !c.history_sides[0] && !c.frame_panel);
	// The fixed replay keys read the Up arrow as D-pad Up.
	bool arrow = false, down_arrow = false;
	for (const auto& [key, button] : pbd::replay_controls::playback_keyboard)
	{
		arrow |= key == "Up" && button == pbd::replay_controls::hud_button && button == up;
		down_arrow |= key == "Down" && button == down;
	}
	check(arrow && down_arrow);
}

PBD_TEST(PbdReplayViewer, UpKeepsItsJobInMenusPromptsAndATakenFight)
{
	using namespace pbd::replay_viewer;
	context dpad{.in_match = true, .round_count = 3, .fighting = true};
	dpad.hud = true;
	context rest = dpad;
	rest.hud = false;
	{
		// An open menu owns Up: it moves the row.
		controller menu;
		menu.poll(0, rest);
		menu.poll(start, rest);
		menu.poll(0, rest);
		check(menu.menu == page::playback && menu.choice == 0);
		const auto moved = menu.poll(up, dpad);
		check(moved.kind == command::none && menu.choice == options_for(page::playback, dpad.takeover).count - 1);
		menu.poll(0, rest);
		check(menu.poll(down, rest).kind == command::none && menu.choice == 0);
	}
	{
		// The time-up prompt owns Up: it moves the choice.
		controller prompt;
		context asked = rest;
		asked.takeover = pbd::replay_takeover::phase::end_prompt;
		prompt.poll(0, asked);
		context asked_up = asked;
		asked_up.hud = true;
		check(prompt.poll(up, asked_up).kind == command::none && prompt.take_choice == end_prompt_rows - 1);
	}
	{
		// A fighter ready to take: Up is a fight input and starts the attempt.
		controller ready;
		context armed = rest;
		armed.takeover = pbd::replay_takeover::phase::armed;
		ready.poll(0, armed);
		context armed_up = armed;
		armed_up.hud = true;
		const auto started = ready.poll(up, armed_up);
		check(started.kind == command::start_take && started.game == up);
	}
	{
		// In control, Up is the fighter's.
		controller taken;
		context fighting = rest;
		fighting.takeover = pbd::replay_takeover::phase::controlling;
		taken.poll(0, fighting);
		context fighting_up = fighting;
		fighting_up.hud = true;
		const auto fought = taken.poll(up, fighting_up);
		check(fought.kind == command::none && fought.game == up);
	}
}

PBD_TEST(PbdReplayViewer, ClicksOnHudAndOnThePictureChangeTheViewOnly)
{
	using namespace pbd::replay_viewer;
	controller c;
	context watching{.in_match = true, .round_count = 3, .fighting = true};
	c.poll(0, watching);
	const auto next = c.pointer(pointer_view, watching, 0);
	check(next.kind == command::cycle_view && next.game == 0 && c.menu == page::none);
	const auto all = c.pointer(pointer_picture, watching, 0);
	check(all.kind == command::full_view && all.game == 0 && c.menu == page::none);
	// A click while Up is held stands for the click alone: Up held on is no second HUD press afterwards.
	context held = watching;
	held.hud = true;
	check(c.poll(up, held).kind == command::cycle_view);
	check(c.pointer(pointer_options, held, up).kind == command::pause && c.menu == page::playback);
	c.pointer(pointer_options, held, up);
	check(c.menu == page::none);
	check(c.poll(up, held).kind == command::none);

	// With the controls hidden a click on nothing is a click on the picture, unless it brought the window forward. Controls
	// still drawn (an open menu) keep their own targets, focusing click or not.
	pointer_surface surface;
	snapshot shown;
	shown.enabled = 1;
	shown.match = 1;
	std::array<pointer_rectangle, 12> rects{};
	rects[0] = {100, 200, 300, 24, 1};
	surface.publish(shown, rects, 1, true);
	check(surface.press(800, 500) && surface.take(page::none, pbd::replay_takeover::phase::watching, 1) == pointer_picture);
	check(surface.press(800, 500, true) && surface.take(page::none, pbd::replay_takeover::phase::watching, 1) == pointer_discard);
	check(surface.press(101, 201, true) && surface.take(page::none, pbd::replay_takeover::phase::watching, 1) == 1);
	surface.publish(shown, rects, 1, false);
	check(surface.press(800, 500) && surface.take(page::none, pbd::replay_takeover::phase::watching, 1) == pointer_discard);
	// The bar's HUD changes the view, but not with the press that brought the window forward.
	rects[1] = {500, 680, 80, 24, pointer_view};
	surface.publish(shown, rects, 2, false);
	check(surface.press(510, 690) && surface.take(page::none, pbd::replay_takeover::phase::watching, 1) == pointer_view);
	check(surface.press(510, 690, true) && surface.take(page::none, pbd::replay_takeover::phase::watching, 1) == pointer_discard);
	surface.publish(shown, rects, 1, true);
	surface.clear();
	check(surface.press(800, 500) && surface.take(page::none, pbd::replay_takeover::phase::watching, 1) == pointer_discard);
}

PBD_TEST(PbdReplayViewer, EachViewDrawsItsOwnGroups)
{
	using namespace pbd::replay_viewer;
	using pbd::watch_view::view;
	snapshot s;
	s.enabled = 1;
	s.speed = 2;
	s.round = 2;
	s.frame = 34 * 60;
	s.strip = {"Koi", "Rook", 2, 1, 0};
	// Full: everything; Overlay: the strip; Controls: the tools; Clean: nothing of PBD's.
	const auto closed = menu_layout(s);
	check(parts(s, closed, view::full, false) == hud_parts{.strip = true, .history = true, .bar = true});
	check(parts(s, closed, view::overlay, false) == hud_parts{.strip = true});
	check(parts(s, closed, view::controls, false) == hud_parts{.history = true, .bar = true});
	check(parts(s, closed, view::clean, false) == hud_parts{});
	// Paused: the mark follows Controls, so Overlay and Clean give a still picture.
	s.paused = 1;
	check(parts(s, closed, view::full, false).paused && parts(s, closed, view::controls, false).paused);
	check(!parts(s, closed, view::overlay, false).paused && !parts(s, closed, view::clean, false).paused);
	s.paused = 0;
	// An open menu brings the bar with it; a leave hold shows its countdown alone; a fighter ready to take shows its help line.
	snapshot menu = s;
	menu.menu = static_cast<std::uint32_t>(page::playback);
	const auto layout = menu_layout(menu);
	const auto open = parts(menu, layout, view::clean, false);
	check(open.bar && !open.history && !open.strip);
	check(help_line(menu, layout) == layout.rows[0].help && prompts(menu, layout).items[0].keys == "{cross}");
	check(parts(s, closed, view::clean, true) == hud_parts{.leave = true});
	check(parts(s, closed, view::full, true).bar && !parts(s, closed, view::full, true).leave);
	snapshot armed = s;
	armed.takeover = pbd::replay_takeover::phase::armed;
	check(parts(armed, closed, view::clean, false).help && !parts(armed, closed, view::clean, false).bar);
	check(!parts(armed, closed, view::full, false).help && parts(armed, closed, view::full, false).bar);
	// The strip with names only, and none without names or a set.
	snapshot named = s;
	named.strip = {"Koi", "Rook"};
	check(parts(named, closed, view::full, false).strip && !named.strip.scored());
	snapshot nobody = s;
	nobody.strip = {};
	check(!parts(nobody, closed, view::full, false).strip && !parts(nobody, closed, view::overlay, false).strip);
	// The readout leaves out "Replay" while playing; paused keeps its word.
	check(status_line(s) == "1x  \xC2\xB7  Round 2  \xC2\xB7  0:34");
	snapshot paused = s;
	paused.paused = 1;
	check(status_line(paused) == "Paused  \xC2\xB7  1x  \xC2\xB7  Round 2  \xC2\xB7  0:34");
	// The strip travels with the published view.
	presentation.store(s);
	check(presentation.load().strip == s.strip);
}

PBD_TEST(PbdReplayViewer, TheSetScoreBesideTheReplayIsReadStrictly)
{
	using pbd::replay_set::parse;
	using pbd::replay_set::score;
	const std::string digest(64, 'a');
	const std::string other(64, 'b');
	const auto file = [&](const std::string& fields)
	{
		return "{\"schema\":\"pbd-replay-set-1\",\"replaySha256\":\"" + digest + "\"" + fields + "}";
	};
	check(parse(file(",\"firstTo\":2,\"left\":1,\"right\":1"), digest) == score{2, 1, 1});
	check(parse(file(",\"firstTo\":10,\"left\":9,\"right\":0"), digest) == score{10, 9, 0});
	// Another replay's file, an extra field, a score of the set's length or more, a negative number, a missing field.
	check(!parse(file(",\"firstTo\":2,\"left\":1,\"right\":1"), other));
	check(!parse(file(",\"firstTo\":2,\"left\":1,\"right\":1,\"game\":3"), digest));
	check(!parse(file(",\"firstTo\":2,\"left\":2,\"right\":0"), digest));
	check(!parse(file(",\"firstTo\":2,\"left\":0,\"right\":3"), digest));
	check(!parse(file(",\"firstTo\":2,\"left\":-1,\"right\":0"), digest));
	check(!parse(file(",\"firstTo\":-1,\"left\":0,\"right\":0"), digest));
	check(!parse(file(",\"firstTo\":11,\"left\":0,\"right\":0"), digest));
	check(!parse(file(",\"firstTo\":2,\"left\":1"), digest));
	check(!parse(file(",\"firstTo\":2,\"left\":1.0,\"right\":0"), digest));
	check(!parse(file(",\"firstTo\":\"2\",\"left\":1,\"right\":0"), digest));
	check(!parse("{\"schema\":\"pbd-replay-set-2\",\"replaySha256\":\"" + digest + "\",\"firstTo\":2,\"left\":1,\"right\":1}", digest));
	check(!parse("", digest) && !parse("not json", digest) && !parse("[]", digest));
	// The game started for one replay reads the same object without the digest, and nothing with one.
	check(parse("{\"schema\":\"pbd-replay-set-1\",\"firstTo\":3,\"left\":2,\"right\":1}") == score{3, 2, 1});
	check(!parse(file(",\"firstTo\":2,\"left\":1,\"right\":1")));
	check(!parse("{\"schema\":\"pbd-replay-set-1\",\"firstTo\":3,\"left\":3,\"right\":1}"));
	check(!parse("{\"schema\":\"pbd-replay-set-1\",\"firstTo\":3,\"left\":1}"));
	// Older sets can have scores on both sides without a known length, even before game one.
	check(parse(file(",\"firstTo\":0,\"left\":0,\"right\":0"), digest) == score{0, 0, 0});
	check(parse("{\"schema\":\"pbd-replay-set-1\",\"firstTo\":0,\"left\":9,\"right\":9}") == score{0, 9, 9});
	check(!parse(file(",\"firstTo\":0,\"left\":10,\"right\":0"), digest));
	check(!parse(file(",\"firstTo\":0,\"left\":0,\"right\":10"), digest));
	check(!parse(file(",\"firstTo\":0,\"left\":-1,\"right\":0"), digest));
	check(!parse(file(",\"firstTo\":0,\"left\":0,\"right\":1.5"), digest));
	check(!parse(file(",\"firstTo\":0,\"left\":0,\"right\":0"), other));
	check(!parse(file(",\"firstTo\":0,\"left\":0,\"right\":0,\"game\":1"), digest));
}
