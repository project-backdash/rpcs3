#include "pbd_test.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/practice/pbd_practice_button_map.h"
#include "Emu/PBD/core/practice/pbd_practice_chords.h"
#include "Emu/PBD/core/practice/pbd_practice_game_pause.h"
#include "Emu/PBD/core/practice/pbd_practice_takes.h"
#include "Emu/PBD/core/practice/pbd_practice_touchpad.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using pbd::test::check;

namespace
{
	// One controller through Practice's chord path a boundary at a time, as the latch runs it: the device report becomes the pad
	// word (the touchpad click through touchpad_click, in the same report as every other button), chord_window reads the
	// restart chord (SELECT with Cross, R3 or a direction: the latch's mask 0xf440), and the game's word is what select_modifier
	// lets through of the device word, which never carries SELECT.
	struct chord_bench
	{
		pbd::practice::controls::touchpad_click touch{pbd::practice::controls::touchpad_mode::split};
		pbd::practice::controls::chord_window window;
		pbd::practice::controls::select_modifier modifier;
		std::uint16_t previous = 0, game = 0;
		bool restart = false;

		void step(std::uint16_t buttons, bool click, std::uint32_t boundary)
		{
			const auto pad = static_cast<std::uint16_t>(buttons | touch.update(click, std::nullopt, true));
			const auto pressed = static_cast<std::uint16_t>(pad & ~previous);
			previous = pad;
			const auto chord = window.update(pad, pressed, boundary);
			const bool select = (pad & 0x0100) != 0;
			restart = select && (chord & 0xf440);
			game = modifier.filter(static_cast<std::uint16_t>(pad & ~0x0100), select, pad);
		}
	};

	void simulate_logged_chord(const auto& tries, std::int64_t offset, int release)
	{
		using namespace pbd::practice::controls;
		using pbd::pad_bits::cross;
		const auto click_from = [&](const auto& p)
		{
			return static_cast<std::int64_t>(p.at) + offset;
		};
		const auto click_to = [&](const auto& p)
		{
			const std::int64_t at = p.at;
			return release == 0 ? at + (std::max)(offset, std::int64_t{0}) + 2 : release == 1 ? at + p.held :
			                                                                                    at + p.held + 4;
		};
		const auto clicked = [&](std::uint32_t b)
		{
			return std::any_of(tries.begin(), tries.end(), [&](const auto& p)
				{
					return b >= click_from(p) && b < click_to(p);
				});
		};
		const auto crossed = [&](std::uint32_t b)
		{
			return std::any_of(tries.begin(), tries.end(), [&](const auto& p)
				{
					return b >= p.at && b < p.at + p.held;
				});
		};
		chord_bench bench;
		std::vector<std::uint32_t> restarts;
		std::vector<bool> reached;
		const std::uint32_t first = tries.front().at - 10, last = tries.back().at + tries.back().held + 10;
		for (std::uint32_t b = first; b <= last; ++b)
		{
			bench.step(crossed(b) ? cross : 0, clicked(b), b);
			if (bench.restart)
				restarts.push_back(b);
			reached.push_back((bench.game & cross) != 0);
		}
		check(restarts.size() == tries.size(), "every touchpad SELECT+Cross from the logs restarts exactly once");
		for (std::size_t i = 0; i < tries.size(); ++i)
		{
			const auto& p = tries[i];
			std::uint32_t chord_at = p.at;
			while (!clicked(chord_at))
				++chord_at;
			check(restarts[i] == chord_at, "the restart comes on the boundary SELECT and Cross are first both down");
			check(chord_at - p.at <= late_select_frames, "only a Cross at most two boundaries ahead of the click reached the game");
			for (std::uint32_t b = p.at; b < p.at + p.held; ++b)
				check(reached[b - first] == (b < chord_at), "from the chord on, Cross stays out of the game until it is released");
		}
		for (std::uint32_t b = first; b <= last; ++b)
			check(crossed(b) || !reached[b - first], "nothing else reaches the game");
	}
} // namespace

PBD_TEST(PbdPracticeControls, TheTouchpadSettingFallsBackToSplit)
{
	using pbd::practice::controls::touchpad_click;
	using pbd::practice::controls::touchpad_mode;
	// PBD_TOUCHPAD_CLICK: select, start, split (the default, and anything unknown); any case.
	using pbd::practice::controls::parse_touchpad_mode;
	check(parse_touchpad_mode("") == touchpad_mode::split && parse_touchpad_mode("select") == touchpad_mode::select &&
			  parse_touchpad_mode("start") == touchpad_mode::start && parse_touchpad_mode("split") == touchpad_mode::split &&
			  parse_touchpad_mode("Split") == touchpad_mode::split && parse_touchpad_mode("START") == touchpad_mode::start &&
			  parse_touchpad_mode("starts") == touchpad_mode::split && parse_touchpad_mode("left") == touchpad_mode::split,
		"the touchpad setting reads select, start or split, and falls back to split");
	check(touchpad_click{}.mode == pbd::practice::controls::configured_touchpad_mode(), "a new click takes the configured mode");
}

PBD_TEST(PbdPracticeControls, InSelectModeEveryClickIsSelect)
{
	using pbd::pad_bits::select;
	using pbd::practice::controls::touchpad_click;
	using pbd::practice::controls::touchpad_mode;
	// select: every click is SELECT, wherever the finger is or whether the pad reports one.
	touchpad_click every;
	every.mode = touchpad_mode::select;
	for (const std::optional<float> x : {std::optional<float>(.2f), std::optional<float>(.8f), std::optional<float>()})
	{
		check(every.update(true, x, true) == select, "select: every click is SELECT");
		every.update(false, {}, true);
	}
	check(every.update(true, .9f, false) == 0, "outside Practice the click presses nothing");
}

PBD_TEST(PbdPracticeControls, InStartModeEveryClickIsStart)
{
	using pbd::pad_bits::start;
	using pbd::practice::controls::touchpad_click;
	using pbd::practice::controls::touchpad_mode;
	// start: every click is START, held until release.
	touchpad_click every;
	every.mode = touchpad_mode::start;
	for (const std::optional<float> x : {std::optional<float>(.2f), std::optional<float>(.8f), std::optional<float>()})
	{
		check(every.update(true, x, true) == start && every.update(true, .1f, true) == start,
			"start: every click is START until it is released");
		check(every.update(false, {}, true) == 0, "released, it presses nothing");
	}
	check(every.update(true, .9f, false) == 0, "outside Practice the click presses nothing");
}

PBD_TEST(PbdPracticeControls, InSplitModeTheHalfUnderTheFingerChooses)
{
	using pbd::pad_bits::select, pbd::pad_bits::start;
	using pbd::practice::controls::touchpad_click;
	using pbd::practice::controls::touchpad_mode;
	// split: left half SELECT, right half START, SELECT without a finger position.
	touchpad_click touch;
	touch.mode = touchpad_mode::split;
	check(touch.update(false, .2f, true) == 0, "touch contact without click must not press a system button");
	check(touch.update(true, .2f, true) == select, "left click must supply SELECT");
	check(touch.update(true, .8f, true) == select && touch.update(true, std::nullopt, true) == select,
		"dragging or losing contact during a click must retain the original modifier");
	check(touch.update(false, .8f, true) == 0 && touch.update(true, .8f, true) == start,
		"release and a new right click must supply START");
	check(touch.update(true, .2f, false) == 0, "touchpad system gestures must remain scoped to Practice");
	touch.update(false, {}, true);
	check(touch.update(true, .5f, true) == start, "the midpoint must belong to the right half");
	touch.reconnect();
	check(!touch.update(true, .2f, true) && !touch.update(true, .8f, true), "a held reconnect must wait for release");
	check(!touch.update(false, {}, true) && touch.update(true, .2f, true) == select, "a fresh click chooses its own side");
}

PBD_TEST(PbdPracticeControls, InSplitModeAClickWithoutAContactIsSelect)
{
	using pbd::pad_bits::select, pbd::pad_bits::start;
	using pbd::practice::controls::touchpad_click;
	using pbd::practice::controls::touchpad_mode;
	touchpad_click touch;
	touch.mode = touchpad_mode::split;
	// A touchpad that is only a button (an arcade stick's on SDL) clicks without ever reporting a contact. That click
	// is SELECT from its first report until release; a contact that appears later in the same click changes nothing.
	check(touch.update(true, std::nullopt, true) == select,
		"a click without a contact is SELECT on its first report");
	check(touch.update(true, .8f, true) == select && touch.update(true, std::nullopt, true) == select,
		"a contact appearing later in the click does not turn it into START");
	check(touch.update(false, std::nullopt, true) == 0 && touch.update(true, std::nullopt, true) == select,
		"every new click without a contact is SELECT again");
	touch.update(false, {}, true);
	check(touch.update(true, std::numeric_limits<float>::quiet_NaN(), true) == select, "an invalid coordinate counts as no contact");
	touch.update(false, {}, true);
	check(touch.update(true, -.1f, true) == select && touch.update(false, {}, true) == 0 && touch.update(true, 1.5f, true) == select,
		"an out-of-range contact counts as no contact");
	touch.update(false, {}, true);
	check(touch.update(true, std::nullopt, false) == 0, "outside Practice a click without a contact presses nothing either");
	touch.update(false, {}, true);
	check(touch.update(true, std::nullopt, true) == select && touch.update(false, {}, true) == 0 && touch.update(true, .7f, true) == start,
		"split on a pad that reports a finger: a position-less click is SELECT, a right-half click START");
}

PBD_TEST(PbdPracticeControls, ATouchpadChordRestartsOnceHoweverTheClickMeetsCross)
{
	using namespace pbd::practice::controls;
	// Cross and the click form one restart when they overlap within the chord window.
	// Exercise clicks before, with and after Cross, and releases before, with and after its release.
	struct press
	{
		std::uint32_t at, held;
	};
	const std::vector<std::vector<press>> logged{
		{{40332, 7}, {40366, 8}, {40386, 7}, {40405, 7}, {40424, 6}},
		{{40719, 10}, {40741, 5}, {40751, 5}, {40760, 6}, {40770, 7}, {40780, 6}, {40791, 7}},
		{{43778, 6}},
		{{45863, 12}},
	};
	for (const auto& tries : logged)
		for (std::int64_t offset = -3; offset <= 2; ++offset)
			for (int release = 0; release < 3; ++release)
				simulate_logged_chord(tries, offset, release);
}

PBD_TEST(PbdPracticeControls, ATouchpadClickLeavesNothingInTheRecording)
{
	using namespace pbd::practice::controls;
	using pbd::pad_bits::cross, pbd::pad_bits::square, pbd::pad_bits::select, pbd::pad_bits::start;
	// SELECT withholds the live controller's buttons from P2's recording; SELECT+Circle or a fresh START ends it.
	// A click without a contact supplies SELECT, so it records nothing alone and ends the take with Circle.
	touchpad_click touch{touchpad_mode::split};
	record_stop stop;
	select_modifier take_filter;
	menu_start menu;
	std::vector<std::uint16_t> take;
	std::uint16_t previous = 0;
	std::size_t tail = 0;
	struct outcome
	{
		bool chord, start;
	};
	const auto boundary = [&](std::uint16_t buttons, bool click, std::uint32_t index)
	{
		const auto pad = static_cast<std::uint16_t>(buttons | touch.update(click, std::nullopt, true));
		const auto pressed = static_cast<std::uint16_t>(pad & ~previous);
		previous = pad;
		const bool chord = stop.update(pad, pressed, index, take.size(), tail);
		// idle: recording in the match with no menu open; ready: no restart pending and the game's pause readable.
		const bool start_press = menu.update((pad & start) != 0, (pressed & start) != 0, (pad & select) != 0, false, true, true);
		take.push_back(take_filter.filter(static_cast<std::uint16_t>(pad & ~(select | start)), (pad & select) != 0, pad));
		return outcome{chord, start_press};
	};
	std::uint32_t index = 30319;
	for (int i = 0; i < 9; ++i)
		check(!boundary(0, false, index++).chord, "neutral before the throw");
	for (int i = 0; i < 8; ++i)
		check(!boundary(square | cross, false, index++).chord, "the 1+3 throw is recorded");
	for (int tap = 0; tap < 3; ++tap)
	{
		for (int i = 0; i < 6; ++i)
		{
			const auto result = boundary(0, true, index++);
			check(!result.chord && !result.start, "a click alone neither ends the take nor opens anything");
		}
		for (int i = 0; i < 10; ++i)
			boundary(0, false, index++);
	}
	check(std::count(take.begin(), take.end(), static_cast<std::uint16_t>(square | cross)) == 8 &&
			  std::count(take.begin(), take.end(), std::uint16_t{0}) == static_cast<std::ptrdiff_t>(take.size() - 8),
		"the take holds the throw and nothing of the clicks");
	const auto result = boundary(start, false, index++);
	check(result.start && !result.chord, "the first START press during the take ends it");
	check(!boundary(start, false, index++).start, "a START still held does not act twice");
	boundary(0, false, index++);
	touch.mode = touchpad_mode::start;
	const auto click = boundary(0, true, index++);
	check(click.start && !click.chord, "a click in Start mode ends the recording without Circle");
	check(!boundary(0, true, index++).start, "holding the click does not act twice");
}

PBD_TEST(PbdPracticeControls, TouchpadSelectAndCircleEndTheRecording)
{
	using namespace pbd::practice::controls;
	using pbd::pad_bits::circle, pbd::pad_bits::select;
	for (std::uint32_t early = 0; early <= late_select_frames; ++early)
	{
		touchpad_click touch{touchpad_mode::split};
		record_stop stop;
		std::uint16_t previous = 0;
		std::size_t tail = 99, recorded = 50;
		bool stopped = false;
		for (std::uint32_t b = 200; b < 210 && !stopped; ++b)
		{
			const auto pad = static_cast<std::uint16_t>(circle | touch.update(b >= 200 + early, std::nullopt, true));
			const auto pressed = static_cast<std::uint16_t>(pad & ~previous);
			previous = pad;
			stopped = stop.update(pad, pressed, b, recorded++, tail);
			check(stopped == (b == 200 + early), "touchpad SELECT and Circle end the take on the boundary both are down");
		}
		check(stopped && tail == early, "a Circle up to two boundaries ahead of the click is the chord's tail");
	}
	{
		touchpad_click touch{touchpad_mode::split};
		record_stop stop;
		std::size_t tail = 99;
		const auto pad = [&](bool circle_down, bool click)
		{
			return static_cast<std::uint16_t>((circle_down ? circle : 0) | touch.update(click, std::nullopt, true));
		};
		check(!stop.update(pad(false, true), select, 300, 10, tail), "the click alone is not the stop");
		check(stop.update(pad(true, true), circle, 301, 11, tail) && tail == 0, "Circle under the click ends the take");
	}
	{
		menu_start menu;
		check(!menu.update(true, true, true, false, true, true), "touchpad SELECT held with START is the Exit hold, as with the SELECT button");
	}
}

PBD_TEST(PbdPracticeControls, ACrossHeldLongBeforeTheClickIsNoChord)
{
	using namespace pbd::practice::controls;
	using pbd::pad_bits::cross;
	// Cross held three boundaries before the click is an ordinary 3: no restart, and from the click on it is withheld until
	// released, after the click as well.
	chord_bench bench;
	bool restarted = false;
	for (std::uint32_t b = 100; b < 120; ++b)
	{
		bench.step(b >= 100 && b < 112 ? cross : 0, b >= 103 && b < 106, b);
		restarted |= bench.restart;
		check(((bench.game & cross) != 0) == (b < 103), "a 3 already under way is withheld from the click until released");
	}
	check(!restarted, "a Cross held longer before the click is not the restart chord");
}

PBD_TEST(PbdPracticeControls, AFreshCrossAfterTheChordReachesTheGame)
{
	using namespace pbd::practice::controls;
	using pbd::pad_bits::cross;
	// A press after the chord's Cross was released is a real 3 again.
	chord_bench bench;
	for (std::uint32_t b = 100; b < 108; ++b)
		bench.step(b < 106 ? cross : 0, b < 104, b);
	bench.step(cross, false, 108);
	check(bench.game == cross, "a fresh Cross after the chord was released reaches the game");
}

// Ending a take, boundary by boundary: START (each press up to twice), SELECT from the button or a touchpad click without a
// contact (up to twice), Circle, and a 1+3 held throughout or not. The take ends at the first boundary where START is
// newly pressed without SELECT (SELECT+START is the Exit hold, also when SELECT lifts first) or SELECT+Circle completes,
// whatever else is held; the touchpad ends it exactly as the button does.
PBD_TEST(PbdPracticeControls, ARecordingEndsAtTheFirstStartOrSelectCircle)
{
	using namespace pbd::practice::controls;
	using intervals = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
	using pbd::pad_bits::select, pbd::pad_bits::start, pbd::pad_bits::circle;
	[[maybe_unused]] constexpr std::uint16_t throw_13 = 0x00c0;
	constexpr std::uint32_t frames = 6;
	std::vector<intervals> sets{{}};
	for (std::uint32_t a = 0; a < frames; ++a)
		for (std::uint32_t b = a + 1; b <= frames; ++b)
		{
			sets.push_back({{a, b}});
			for (std::uint32_t c = b + 1; c < frames; ++c)
				for (std::uint32_t d = c + 1; d <= frames; ++d)
					sets.push_back({{a, b}, {c, d}});
		}
	const auto in = [](const intervals& v, std::uint32_t t)
	{
		return std::any_of(v.begin(), v.end(), [t](const auto& i)
			{
				return t >= i.first && t < i.second;
			});
	};
	const auto stop_at = [&](const intervals& st, const intervals& s, const intervals& ci, bool held, bool touchpad)
	{
		touchpad_click touch{touchpad_mode::split};
		menu_start menu;
		record_stop stop;
		std::uint16_t previous = 0;
		std::size_t tail = 0;
		for (std::uint32_t n = 0; n < frames + 2; ++n)
		{
			const bool click = in(s, n);
			const std::uint16_t system = touchpad ? touch.update(click, std::nullopt, true) : click ? select :
			                                                                                          std::uint16_t{0};
			const auto pad = static_cast<std::uint16_t>((in(st, n) ? start : 0) | (in(ci, n) ? circle : 0) | (held ? throw_13 : 0) | system);
			const auto pressed = static_cast<std::uint16_t>(pad & ~previous);
			previous = pad;
			// idle: the take is recording with no menu open; ready: no restart pending (none can be, while recording) and the
			// game's pause readable.
			const bool by_start = menu.update((pad & start) != 0, (pressed & start) != 0, (pad & select) != 0, false, true, true);
			const bool by_chord = stop.update(pad, pressed, n, n, tail);
			if (by_start || by_chord)
				return static_cast<std::int64_t>(n);
		}
		return std::int64_t{-1};
	};
	for (const auto& st : sets)
		for (const auto& s : sets)
			for (const auto& ci : {intervals{}, intervals{{1, 3}}, intervals{{2, 6}}})
			{
				std::int64_t expected = -1;
				for (std::uint32_t n = 0; n < frames + 2 && expected < 0; ++n)
				{
					const bool start_edge = in(st, n) && !(n > 0 && in(st, n - 1));
					const bool chord = in(s, n) && in(ci, n) && ((!(n > 0 && in(s, n - 1))) || !(n > 0 && in(ci, n - 1)));
					if ((start_edge && !in(s, n)) || chord)
						expected = n;
				}
				for (const bool held : {false, true})
				{
					check(stop_at(st, s, ci, held, false) == expected, "the take ends at the first START press without SELECT, or SELECT+Circle");
					check(stop_at(st, s, ci, held, true) == expected, "a touchpad click without a contact ends the take as the SELECT button does");
				}
			}
}

PBD_TEST(PbdPracticeControls, AShoulderPlaysTheAttacksItIsGiven)
{
	using namespace pbd::practice::controls;
	button_map map = defaults;
	check(parse_mapping("128,16,64,32,144,96,160,80", map), "owner mapping must accept face attacks and shoulder pairs");
	check(map_attacks(0x0004, map) == 0x0090 && map_attacks(0x0008, map) == 0x0060, "shoulders must emit configured attack pairs");
	check(map_attacks(0x0001, map) == 0x00a0 && map_attacks(0x0002, map) == 0x0050, "triggers must emit configured attack pairs");
	check(map_attacks(0xa900 | 0x000c, map) == 0xa9f0, "remap must preserve directions and system buttons while combining attacks");
	check(map_attacks(0xff00, map) == 0xff00 && map_attacks(0x000f, defaults) == 0, "unmapped shoulders must be off and system bits preserved");
}

PBD_TEST(PbdPracticeControls, ARefusedMappingLeavesTheAcceptedOne)
{
	using namespace pbd::practice::controls;
	button_map map = defaults;
	check(parse_mapping("128,16,64,32,144,96,160,80", map));
	const auto original = map;
	for (const auto invalid : {"128,16,64,32,0,0,0", "128,16,64,32,0,0,0,0,0", "128,16,64,32,0,0,0,", "128,16,64,32,-1,0,0,0",
			 "128,16,64,32,256,0,0,0", "128,16,64,32,4,0,0,0", "128,16,64,32, 0,0,0,0"})
	{
		check(!parse_mapping(invalid, map), "malformed mapping or unsupported macro must be refused");
		check(map == original, "refused mapping must leave last accepted mapping intact");
	}
}

PBD_TEST(PbdPracticeControls, AMacroPlaysEachOfItsAttacks)
{
	using namespace pbd::practice::controls;
	button_map map = defaults;
	for (const auto mask : {208, 176, 224, 112, 240})
	{
		check(parse_mapping("128,16,64,32," + std::to_string(mask) + ",0,0,0", map), "triple and four-button macros must be accepted");
		check(map_attacks(0x0004, map) == mask, "the physical shoulder must emit every attack in its macro");
	}
	check(parse_mapping("16,128,32,64,0,0,0,0", map) && map_attacks(0x0080 | 0x0040, map) == 0x0030, "owner face-button swaps must apply too");
	check(parse_mapping("0,0,0,0,0,0,0,0", map) && map_attacks(0xffff, map) == 0xff00, "off mapping must not suppress system buttons");
}

PBD_TEST(PbdPracticeControls, TheStickClicksCanBeAttacks)
{
	using namespace pbd::practice::controls;
	button_map map = defaults;
	// The stick clicks follow the eight; eight masks alone leave both off, as the launcher sends them while neither has an action.
	check(parse_mapping("128,16,64,32,0,0,0,0,144,0", map) && map_attacks(0x0200 | 0x1000, map) == (0x1000 | 0x0090) &&
			  map_attacks(0x0400, map) == 0x0400 && r3_remembers(map),
		"L3 given 1+2 is 1+2 in the fight; R3 with no action stays the click, Remember");
	check(parse_mapping("128,16,64,32,0,0,0,0,0,32", map) && map_attacks(0x0400 | 0x0040, map) == 0x0060 && !r3_remembers(map),
		"R3 given 4 is 4 in the fight and no longer Remember");
	check(parse_mapping("128,16,64,32,0,0,0,0", map) && map[8] == 0 && map[9] == 0 && r3_remembers(map), "eight masks: both clicks off");
	for (const auto invalid : {"128,16,64,32,0,0,0,0,0", "128,16,64,32,0,0,0,0,0,0,0", "128,16,64,32,0,0,0,0,0,4"})
		check(!parse_mapping(invalid, map), "nine or eleven masks, or a click with no attack's bits, are refused");
}

PBD_TEST(PbdPracticeControls, SelectPairsWithACrossPressedJustBeforeIt)
{
	using namespace pbd::practice::controls;
	using pbd::pad_bits::select, pbd::pad_bits::cross;
	constexpr std::uint16_t back = pbd::pad_bits::left;
	{
		chord_window window;
		check(window.update(cross, cross, 100) == cross, "Cross alone is an ordinary press");
		check(window.update(select | cross, select, 101) == (select | cross), "SELECT one frame after Cross is SELECT+Cross");
	}
	{
		chord_window window;
		window.update(cross, cross, 100);
		window.update(cross, 0, 101);
		check(window.update(select | cross, select, 102) == (select | cross), "SELECT two frames after Cross is SELECT+Cross");
	}
	{
		chord_window window;
		window.update(cross, cross, 100);
		window.update(cross, 0, 101);
		window.update(cross, 0, 102);
		check(window.update(select | cross, select, 103) == select, "a Cross held longer before SELECT is not a chord");
	}
	{
		chord_window window;
		window.update(cross, cross, 100);
		window.update(0, 0, 101);
		check(window.update(select, select, 102) == select, "a released Cross is not paired with a later SELECT");
		check(window.update(select | cross, cross, 103) == cross, "SELECT first: the Cross edge itself forms the chord");
	}
	{
		chord_window window;
		window.update(cross, cross, 100);
		check(window.update(select | cross, select, 101) == (select | cross), "the late SELECT pairs once");
		window.update(cross, 0, 102);
		check(window.update(select | cross, select, 102) == select, "SELECT pressed again does not pair the spent Cross a second time");
	}
	{
		chord_window window;
		window.update(select | cross, cross, 100);
		window.update(cross, 0, 101);
		check(window.update(select | cross, select, 102) == select, "a Cross already pressed under SELECT is not paired again");
	}
	{
		chord_window window;
		window.update(back, back, 100);
		check(window.update(select | back, select, 101) == select, "a direction just before SELECT is never paired: walls need a fresh press");
	}
}

PBD_TEST(PbdPracticeControls, SelectAndCircleEndTheRecordingAndLeaveNoTail)
{
	using namespace pbd::practice::controls;
	using pbd::pad_bits::select, pbd::pad_bits::circle;
	{
		// record_stop.update(pad, pressed, boundary, recorded, tail)
		std::size_t tail = 99;
		record_stop stop;
		check(!stop.update(circle, circle, 100, 10, tail) && tail == 0, "Circle alone is part of the take");
		check(!stop.update(circle, 0, 101, 11, tail), "a held Circle does not stop the take");
		check(stop.update(select | circle, select, 102, 12, tail) && tail == 2,
			"SELECT two frames after Circle is the stop, and the two frames Circle reached are its tail");
	}
	{
		std::size_t tail = 99;
		record_stop stop;
		stop.update(circle, circle, 100, 40, tail);
		stop.update(circle, 0, 101, 41, tail);
		stop.update(circle, 0, 102, 42, tail);
		check(stop.update(select | circle, select, 103, 43, tail) && tail == 0,
			"SELECT with a Circle held longer still stops the take, and that Circle stays in it");
	}
	{
		std::size_t tail = 99;
		record_stop stop;
		check(!stop.update(select, select, 100, 5, tail), "SELECT alone does not stop the take");
		check(stop.update(select | circle, circle, 101, 6, tail) && tail == 0, "Circle under SELECT stops it with no tail");
		check(!stop.update(select | circle, 0, 102, 6, tail), "a chord still held is not pressed again");
		check(!stop.update(select, 0, 103, 6, tail) && stop.update(select | circle, circle, 104, 6, tail), "Circle tapped again under SELECT is a new stop");
	}
	{
		std::size_t tail = 99;
		record_stop stop;
		check(stop.update(select | circle, select | circle, 100, 7, tail) && tail == 0, "both pressed together stop the take");
	}
	{
		std::size_t tail = 99;
		record_stop stop;
		stop.update(circle, circle, 100, 3, tail);
		stop.update(0, 0, 101, 4, tail);
		check(!stop.update(select, select, 102, 4, tail), "a released Circle is not paired with a later SELECT");
	}
	{
		const std::array<std::uint16_t, 6> take{0, 0x80, 0x80, 0, 0x20, 0x20};
		const auto body = take_body(take, 2);
		check(body.size() == 4 && body.data() == take.data(), "the stop chord's tail is left out of the body");
		check(take_body(take, 0).size() == 6 && take_body(take, 99).empty(), "no tail keeps the take; an oversized tail stays inside it");
		check(trailing_neutral_frames(body) == 1 && playback_frames(body, 1, 1, true).size() == 2 && take.size() == 6,
			"the neutral ends are measured inside the tail, and the take keeps every frame");
	}
}

PBD_TEST(PbdPracticeControls, SelectKeepsTheChordsButtonsFromTheGame)
{
	using namespace pbd::practice::controls;
	using pbd::pad_bits::select, pbd::pad_bits::cross, pbd::pad_bits::circle, pbd::pad_bits::start;
	constexpr std::uint16_t back = pbd::pad_bits::left;
	{
		select_modifier modifier;
		check(modifier.filter(back | cross, false, back | cross) == (back | cross), "without SELECT the word passes unchanged and undelayed");
		check(modifier.filter(back | cross, true, select | back | cross) == 0, "SELECT withholds attacks and directions");
		check(modifier.filter(start | back | cross, true, select | start | back | cross) == 0, "SELECT withholds START from the game");
		check(modifier.filter(back | cross, false, back | cross) == back, "a direction returns when SELECT lifts; a chord button held across it does not");
		check(modifier.filter(back | cross, false, back | cross) == back, "the chord button stays withheld while it is still held");
		check(modifier.filter(back, false, back) == back && modifier.filter(back | cross, false, back | cross) == (back | cross),
			"once released, the button presses normally again");
	}
	{
		select_modifier modifier;
		modifier.filter(cross, true, select | cross);
		check(modifier.filter(cross, false, 0) == 0, "a stale device read must not deliver a button the host already released");
		check(modifier.filter(0, false, 0) == 0 && modifier.filter(cross, false, cross) == cross, "both readings released: the next press is real");
	}
	{
		select_modifier modifier;
		check(modifier.filter(circle, true, circle) == 0, "SELECT seen only in the device read still withholds");
		check(modifier.filter(circle, false, cross) == 0, "a button held in another reading is not let through");
	}
	{
		// SELECT+R3 restarts at the remembered position: an action on R3 must not follow when SELECT lifts first.
		using pbd::pad_bits::r3;
		select_modifier modifier;
		check(modifier.filter(r3, true, select | r3) == 0 && modifier.filter(r3, false, r3) == 0, "R3 held across SELECT stays withheld");
		check(modifier.filter(0, false, 0) == 0 && modifier.filter(r3, false, r3) == r3, "pressed again, it is a press");
	}
	{
		select_modifier modifier;
		modifier.filter(cross, true, select | cross);
		check(modifier.filter(0, true, select) == 0, "the chord's Cross is released while SELECT stays down");
		check(modifier.filter(cross, false, cross) == cross, "a Cross pressed again on the boundary SELECT lifts is a new press");
	}
	{
		select_modifier modifier;
		modifier.filter(cross, true, select | cross);
		check(modifier.filter(cross, true, select) == 0 && modifier.filter(cross, false, 0) == 0,
			"a Cross the device read still shows is the same press, not a new one");
	}
}

PBD_TEST(PbdPracticeControls, RestartRetryBudgetExceedsOneHundredEightyFrames)
{
	using namespace pbd::practice::controls;
	check(restart_retry_frames > 180);
}

PBD_TEST(PbdPracticeControls, APlainStartOpensTheMenuOnce)
{
	using pbd::practice::controls::menu_start;
	// update(start_down, start_pressed, select_down, restart_select, idle, ready)
	menu_start boundary_state;
	check(boundary_state.update(true, true, false, false, true, true), "a plain START opens the menu at its own press");
	check(!boundary_state.update(true, false, false, false, true, true), "a START still held after acting does not act again");
}

PBD_TEST(PbdPracticeControls, AStartHeldThroughARestartOpensTheMenuAfterIt)
{
	using pbd::practice::controls::menu_start;
	{
		menu_start boundary_state;
		check(!boundary_state.update(true, true, false, false, true, false), "a START during a pending Restart waits");
		check(!boundary_state.update(true, false, false, false, true, false), "it keeps waiting while the Restart is pending");
		check(boundary_state.update(true, false, false, false, true, true), "it acts at the first boundary after the Restart while still held");
		check(!boundary_state.update(true, false, false, false, true, true), "and only once");
	}
	{
		menu_start boundary_state;
		boundary_state.update(true, true, false, false, true, false);
		check(!boundary_state.update(false, false, false, false, true, false) && !boundary_state.update(false, false, false, false, true, true),
			"a START released before the Restart finished is dropped");
	}
}

PBD_TEST(PbdPracticeControls, AStartUnderTheRestartChordsSelectOpensTheMenu)
{
	using pbd::practice::controls::menu_start;
	menu_start boundary_state;
	check(boundary_state.update(true, true, true, true, true, true), "START with SELECT still held from a restart chord opens the menu");
	menu_start waiting;
	check(!waiting.update(true, true, true, true, true, false) && waiting.update(true, false, true, true, true, true),
		"START under the restart chord's SELECT, pressed while that Restart is pending, opens the menu after it");
}

PBD_TEST(PbdPracticeControls, SelectAndStartFromNeutralNeverOpenTheMenu)
{
	using pbd::practice::controls::menu_start;
	menu_start boundary_state;
	check(!boundary_state.update(true, true, true, false, true, true), "SELECT+START from neutral is the Exit hold, never the menu");
	check(!boundary_state.update(true, false, false, false, true, true), "lifting SELECT first must not turn the Exit hold into a menu press");
	check(!boundary_state.update(true, false, false, false, true, true), "nor later while START stays held");
	check(!boundary_state.update(false, false, false, false, true, true) && boundary_state.update(true, true, false, false, true, true),
		"a fresh START after releasing opens the menu as usual");
}

PBD_TEST(PbdPracticeControls, AStartTheMenuOwnsIsNotKept)
{
	using pbd::practice::controls::menu_start;
	{
		menu_start boundary_state;
		check(!boundary_state.update(true, true, false, false, false, true), "a START the open menu owns (closing it) is not kept");
		check(!boundary_state.update(true, false, false, false, true, true), "so the closing START cannot reopen the menu");
	}
	{
		menu_start boundary_state;
		boundary_state.update(true, true, false, false, true, false);
		check(!boundary_state.update(true, false, false, false, false, true) && !boundary_state.update(true, false, false, false, true, true),
			"a kept START is dropped once something else owns START");
	}
}

PBD_TEST(PbdPracticeControls, APressDuringAPassingUnreadPauseWaitsForTheNextReading)
{
	pbd::practice::controls::unread_pause pause;
	constexpr auto start = pbd::pad_bits::start;
	const auto step = [&](bool readable, std::uint16_t pressed)
	{
		const bool without = pause.lasts(readable, pressed, start);
		return std::pair{without, pressed};
	};
	check(step(true, 0) == std::pair{false, std::uint16_t{0}});
	check(step(false, start) == std::pair{false, std::uint16_t{0}}, "one unread boundary does not leave Practice");
	check(step(true, 0) == std::pair{false, start}, "Start acts at the next reading");
	check(step(true, 0) == std::pair{false, std::uint16_t{0}}, "and once only");
	for (std::uint32_t i = 0; i < pause.passing_boundaries; ++i)
		check(step(false, i == 0 ? start : std::uint16_t{0}) == std::pair{false, std::uint16_t{0}});
	check(step(false, 0) == std::pair{true, std::uint16_t{0}});
	check(step(false, pbd::pad_bits::down) == std::pair{true, pbd::pad_bits::down});
	check(step(true, 0) == std::pair{false, start});
	check(step(true, 0) == std::pair{false, std::uint16_t{0}});
}
