#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_watch_view.h"

#include <array>
#include <string>

using pbd::test::check;
using namespace pbd::watch_view;

PBD_TEST(PbdWatchView, OnePressMovesThroughTheFourViewsInOrder)
{
	check(next(view::full) == view::overlay);
	check(next(view::overlay) == view::controls);
	check(next(view::controls) == view::clean);
	check(next(view::clean) == view::full);
	// Full and Overlay show the names and score; Full and Controls the viewer's tools; Clean neither.
	check(overlay_on(view::full) && controls_on(view::full));
	check(overlay_on(view::overlay) && !controls_on(view::overlay));
	check(!overlay_on(view::controls) && controls_on(view::controls));
	check(!overlay_on(view::clean) && !controls_on(view::clean));
	// The cover hides the game's own names. Only cards over the visible game belong to Overlay.
	for (const auto v : {view::full, view::overlay, view::controls, view::clean})
	{
		check(cards_on(v, true));
		check(cards_on(v, false) == overlay_on(v));
	}
}

PBD_TEST(PbdWatchView, SavedNamesRoundTripAndAnythingElseIsFull)
{
	for (const auto v : {view::full, view::overlay, view::controls, view::clean})
		check(parse(name(v)) == v);
	check(name(view::full) == "full" && name(view::overlay) == "overlay" && name(view::controls) == "controls" && name(view::clean) == "clean");
	for (const std::string_view other : {"", "x", "FULL", "Clean", " clean", "clean ", "null"})
		check(parse(other) == view::full);
	check(saved(R"({"game":{"watchView":"clean"},"video":{"vsync":true}})") == view::clean);
	check(saved(R"({"game":{"practiceOnlineStrip":"fade-5","watchView":"overlay"}})") == view::overlay);
	for (const std::string_view settings : {R"({"game":{"watchView":null}})", R"({"game":{"watchView":"x"}})", R"({"game":{"watchView":""}})",
			 R"({"game":{"watchView":3}})", R"({"game":{}})", R"({"game":"clean"})", R"({})", "", "not json", R"({"watchView":"clean"})"})
		check(saved(settings) == view::full);
}

PBD_TEST(PbdWatchView, ABroadcastNeverAppliesTheView)
{
	check(applies(true, false, false) && applies(false, true, false) && applies(true, true, false));
	check(!applies(false, false, false));
	check(!applies(false, true, true) && !applies(true, false, true) && !applies(true, true, true));
	check(effective(view::clean, false) == view::full && effective(view::controls, false) == view::full);
	check(effective(view::clean, true) == view::clean);
}

PBD_TEST(PbdWatchView, ASavedViewIsInPlaceBeforeTheFirstCompose)
{
	state s;
	check(current(s) == view::full && revision(s) == 0);
	start(saved(R"({"game":{"watchView":"clean"}})"), s);
	check(current(s) == view::clean && revision(s) == 1 && !changed(s));
	// Only the first start counts: a second viewer or watch in the same game keeps the value it has.
	start(view::overlay, s);
	check(current(s) == view::clean && revision(s) == 1);
	// A saved Full changes nothing and moves no revision.
	state plain;
	start(view::full, plain);
	check(current(plain) == view::full && revision(plain) == 0 && !changed(plain));
}

PBD_TEST(PbdWatchView, ThePlayersPressIsAChangeAndAStartAfterItKeepsIt)
{
	state s;
	cycle(s);
	check(current(s) == view::overlay && changed(s) && revision(s) == 1);
	start(view::clean, s);
	check(current(s) == view::overlay);
	cycle(s);
	cycle(s);
	cycle(s);
	check(current(s) == view::full && revision(s) == 4 && changed(s));
	// A click on the picture brings every layer back; it is the player's change too.
	state hidden;
	start(view::clean, hidden);
	show_all(hidden);
	check(current(hidden) == view::full && changed(hidden) && revision(hidden) == 2);
	show_all(hidden);
	check(revision(hidden) == 2);
}

PBD_TEST(PbdWatchView, AHeldGameTakesTheHandedViewOnlyFromAnExactFile)
{
	check(handed(R"({"schema":"pbd-watch-view-1","view":"clean"})") == view::clean);
	check(handed(R"({"view":"controls","schema":"pbd-watch-view-1"})") == view::controls);
	check(handed("{\"schema\":\"pbd-watch-view-1\",\"view\":\"full\"}\n") == view::full);
	for (const std::string_view wrong : {"", "{}", R"({"schema":"pbd-watch-view-1"})", R"({"schema":"pbd-watch-view-2","view":"clean"})",
			 R"({"schema":"pbd-watch-view-1","view":"Clean"})", R"({"schema":"pbd-watch-view-1","view":"x"})", R"({"schema":"pbd-watch-view-1","view":""})",
			 R"({"schema":"pbd-watch-view-1","view":null})", R"({"schema":"pbd-watch-view-1","view":2})",
			 R"({"schema":"pbd-watch-view-1","view":"clean","extra":1})", R"(["pbd-watch-view-1","clean"])", "not json"})
		check(!handed(wrong));
	// The handed view is the launcher's saved value: it is not a change of this run, and it replaces the start-up value.
	state s;
	start(view::overlay, s);
	hand(view::clean, s);
	check(current(s) == view::clean && !changed(s));
	// A held game bound with no view handed keeps what it started with.
	state kept;
	start(view::controls, kept);
	check(current(kept) == view::controls);
}

PBD_TEST(PbdWatchView, StripDataWithNamesOnlyDrawsWithoutAScore)
{
	strip none;
	check(!none.drawn() && !none.scored());
	strip names{"Koi", "Rook"};
	check(names.drawn() && !names.scored());
	strip set{"Koi", "Rook", 2, 1, 1};
	check(set.drawn() && set.scored());
	// The crest omits FIRST TO for zero, but both score blocks still draw, including a known 0-0.
	strip opening{"Koi", "Rook", 0, 0, 0};
	strip older{"Koi", "Rook", 0, 9, 2};
	check(opening.drawn() && opening.scored() && opening.first_to == 0);
	check(older.scored() && older.left_score == 9 && older.right_score == 2 && older.first_to == 0);
	strip nameless;
	nameless.first_to = 3;
	check(nameless.drawn() && nameless.scored());
}

PBD_TEST(PbdWatchView, TheClickThatFocusesTheWindowIsNotAClickOnThePicture)
{
	focus_clicks clicks;
	// The pointer passes over the game while another window has the focus, then the press brings the game forward. The
	// focus may already show as gained when the press arrives.
	check(!clicks.pointer(false, false));
	check(!clicks.pointer(true, true));
	// The next press on the focused window counts.
	check(clicks.pointer(true, true));
	check(!clicks.pointer(false, true));
	check(clicks.pointer(true, true));
	// Away and back by the keyboard: the first press counts only once the pointer has moved over the focused window.
	clicks.lost();
	check(!clicks.pointer(true, true));
	clicks.lost();
	check(!clicks.pointer(false, true));
	check(clicks.pointer(true, true));
	// A press that arrives before the window shows the focus does not count either.
	focus_clicks fresh;
	check(!fresh.pointer(true, false));
	check(!fresh.pointer(true, false));
	check(!fresh.pointer(false, true));
	check(fresh.pointer(true, true));
}
