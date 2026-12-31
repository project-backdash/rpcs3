#include "pbd_test.h"
#include "pbd_test_directory.h"
#include "test_switches.h"

#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_controller_mapper.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/core/practice/pbd_practice_match_prompt.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/util/pbd_small_file.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using pbd::test::check;

PBD_TEST(PbdGameOverlay, NeverAcceptATitleOnlyPrefixOfALongerMenu)
{
	std::istringstream panel("title\nchoice one\nchoice two\n");
	panel.seekg(6);
	check(!pbd::small_file::read_measured(panel, 64).value);
	panel.seekg(0, std::ios::end);
	check(pbd::small_file::read_measured(panel, 64).value == panel.str());
}

PBD_TEST(PbdGameOverlay, AnIdenticalFileTimeCannotHideANewerGenerationForever)
{
	using namespace std::chrono_literals;
	pbd::game_overlay::command_stamp cache;
	const std::filesystem::file_time_type stamp{};
	const std::chrono::steady_clock::time_point now{};
	check(!cache.unchanged(stamp, now));
	cache.remember(stamp, now, true);
	check(!cache.unchanged(stamp, now + 8ms), "look again immediately after a change");
	cache.remember(stamp, now + 8ms, false);
	check(!cache.unchanged(stamp + 1s, now + 16ms));
	check(cache.unchanged(stamp, now + 16ms));
	check(!cache.unchanged(stamp, now + 72ms));
}

PBD_TEST(PbdGameOverlay, TheMenuFollowsItsChannel)
{
	pbd::test::test_switches switches{{"PBD_MENU_CHANNEL", std::nullopt}};
	check(!pbd::game_overlay::requested());
	switches.set("PBD_MENU_CHANNEL", "");
	check(!pbd::game_overlay::requested());
	switches.set("PBD_MENU_CHANNEL", "menu");
	check(pbd::game_overlay::requested());
	switches.set("PBD_MENU_CHANNEL", std::nullopt);
	check(!pbd::game_overlay::requested());
}

// The renderer makes the wait notices for a two-PC session configured at launch and for a game held ready for a match, whose
// role arrives with the match bind after the overlays exist.
PBD_TEST(PbdGameOverlay, SessionWaitRequestedInWarmGame)
{
	pbd::test::test_switches switches{{"PBD_PEER_ROLE", std::nullopt}, {"PBD_MATCH_STANDBY_CHANNEL", std::nullopt}};
	check(!pbd::session_wait::requested(), "a game with no session makes no wait notices");
	switches.set({{"PBD_PEER_ROLE", ""}, {"PBD_MATCH_STANDBY_CHANNEL", ""}});
	check(!pbd::session_wait::requested(), "empty switches are off");
	switches.set("PBD_PEER_ROLE", "0");
	check(pbd::session_wait::requested(), "a two-PC session configured at launch");
	switches.set("PBD_PEER_ROLE", std::nullopt);
	const auto channel = std::filesystem::temp_directory_path() / "pbd-held-match";
	switches.set("PBD_MATCH_STANDBY_CHANNEL", pbd::env::to_utf8(channel));
	check(pbd::session_wait::requested(), "a game held ready for a match");
}

PBD_TEST(PbdGameOverlay, RecoveryWaitDoesNotTreatFightButtonsAsLeave)
{
	namespace modal = pbd::session_wait;
	for (const auto kind : {modal::leave_kind::set, modal::leave_kind::session})
	{
		modal::leave_read read;
		for (unsigned ms = 0; ms <= 90250; ms += 125)
		{
			const auto pad = ms % 250 ? std::uint16_t{0x00f0} : std::uint16_t{0};
			read = modal::read_leave(std::chrono::milliseconds(ms), kind, pad, read);
			check(!read.chosen && read.held_ms < 2000, "an attack press ended the protected recovery wait");
		}
	}
	// A held fight input cannot arm Leave, even after the whole recovery window.
	for (const auto kind : {modal::leave_kind::set, modal::leave_kind::session})
	{
		modal::leave_read read;
		for (unsigned ms = 0; ms <= 90250; ms += 125)
		{
			read = modal::read_leave(std::chrono::milliseconds(ms), kind, modal::leave_button, read);
			check(!read.chosen && !read.released && read.held_ms == 0);
		}
	}
}

PBD_TEST(PbdGameOverlay, SingleInputsDoNotRestartTheWaitForTheOtherPc)
{
	namespace modal = pbd::session_wait;
	using namespace std::chrono_literals;
	modal::input_stall stall;
	std::uint32_t boundary = 0;
	// Pacing at the prediction limit, frame after frame, never adds up to a stall.
	for (; boundary < 600; ++boundary)
	{
		check(!stall.shows(16ms, stall.enter(boundary)));
		stall.add(16ms);
	}
	// One long hold counts until the game has played on.
	stall.enter(boundary++);
	stall.add(10s);
	check(stall.enter(boundary) >= 10s && stall.shows(100ms, 10s) && !stall.shows(99ms, 10s));
	stall.leave.offered = true;
	for (const auto end = boundary + 2 * modal::input_stall::frames; boundary < end; ++boundary)
		stall.enter(boundary);
	check(stall.enter(boundary) == 0s && !stall.leave.offered, "the game played on");
	// The next screen's wait begins afresh, though nothing waited, and nothing asked, during the round before it.
	stall.add(32s, {true, false, true, 30100ms, 1900});
	boundary += 600;
	check(stall.enter(boundary) == 0s && !stall.leave.released && !stall.leave.held_from, "a round was played between the waits");
	// One input for each 400 ms: no hold is long, yet Leave opens after its 30 seconds.
	for (std::uint32_t frame = 0; frame < 75; ++frame)
	{
		stall.enter(boundary++);
		stall.add(400ms);
	}
	check(stall.enter(boundary) == modal::leave_after);
}

PBD_TEST(PbdGameOverlay, HiddenInputWaitsCannotJoinTwoCirclePresses)
{
	namespace modal = pbd::session_wait;
	using namespace std::chrono_literals;
	for (const auto kind : {modal::leave_kind::set, modal::leave_kind::session})
	{
		modal::input_stall stall;
		stall.enter(0);
		stall.add(30s);
		stall.leave = modal::read_leave(30s, kind, 0, {});
		stall.leave = modal::read_leave(30s, kind, modal::leave_button, stall.leave);
		for (std::uint32_t frame = 1; frame <= 25; ++frame)
		{
			const auto total = stall.enter(frame);
			check(!stall.shows(80ms, total + 80ms));
			stall.add(80ms);
		}
		const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(stall.enter(26)) + 110ms;
		check(waited == 32110ms && stall.shows(110ms, waited));
		const auto pressed = modal::read_leave(waited, kind, modal::leave_button, stall.leave);
		check(!pressed.chosen && !pressed.held_ms, "an unobserved release joined two separate presses");
		// Consecutive visible waits still count one deliberate hold.
		auto read = modal::read_leave(waited, kind, 0, pressed);
		read = modal::read_leave(waited, kind, modal::leave_button, read);
		stall.add(110ms, read);
		for (std::uint32_t frame = 27; frame <= 31; ++frame)
		{
			const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(stall.enter(frame)) + 400ms;
			stall.add(400ms, modal::read_leave(now, kind, modal::leave_button, stall.leave));
			check(stall.leave.chosen == (frame == 31));
		}
	}
}

PBD_TEST(PbdGameOverlay, WaitLeaveRequiresAnUninterruptedTwoSecondHoldAndResetsItsFill)
{
	namespace modal = pbd::session_wait;
	using std::chrono::milliseconds;
	for (const auto kind : {modal::leave_kind::set, modal::leave_kind::session})
	{
		auto read = modal::read_leave(milliseconds(30000), kind, 0, {});
		check(read.offered && read.released && !read.chosen);
		read = modal::read_leave(milliseconds(30005), kind, modal::leave_button, read);
		read = modal::read_leave(milliseconds(31005), kind, modal::leave_button, read);
		check(!read.chosen && read.held_ms == 1000);
		read = modal::read_leave(milliseconds(31010), kind, 0, read);
		check(!read.chosen && read.held_ms == 0 && !read.held_from);
		read = modal::read_leave(milliseconds(31015), kind, modal::leave_button, read);
		read = modal::read_leave(milliseconds(33014), kind, modal::leave_button, read);
		check(!read.chosen && read.held_ms == 1999);
		read = modal::read_leave(milliseconds(33015), kind, modal::leave_button, read);
		check(read.chosen && read.held_ms == 2000);
		check(!modal::read_leave(milliseconds(33020), modal::leave_kind::none, modal::leave_button, read).chosen);
		read = modal::read_leave(milliseconds(0), kind, modal::leave_button, read);
		check(!read.offered && !read.chosen && !read.released && !read.held_from && read.held_ms == 0);
	}
}

PBD_TEST(PbdGameOverlay, DeliberateMenuWaitRequiresContinuingPolls)
{
	using pbd::game_overlay::hold_live;
	constexpr std::uint64_t minute = 60'000'000'000ull;
	check(hold_live(3 * minute, 3 * minute - 5'000'000));
	check(hold_live(3 * minute, 3 * minute - 1'000'000'000));
	check(!hold_live(3 * minute, 3 * minute - 1'000'000'001));
	check(!hold_live(3 * minute, minute));
	check(!hold_live(3 * minute, 0));
	check(!hold_live(minute, minute + 1));
}

PBD_TEST(PbdGameOverlay, ChallengerOnlyInterruptsLocalPracticeForBoundedOffers)
{
	using namespace pbd::game_overlay;
	using pbd::practice::match_prompt::interrupts;
	const auto offer = parse("PBD-MENU-1\ngeneration=1\nvisible=1\nkind=challenger\ntitle=A%20NEW%20CHALLENGER\n"
							 "row=1|Join%20Battle|\nrow=1|Decline|\ntimer=25000|24000|Join%20Battle||0\n");
	check(offer.value && offer.value->kind == panel_kind::challenger);
	auto panel = *offer.value;
	for (const auto duration : {15000u, 20000u, 24000u})
	{
		panel.timer.total_ms = duration;
		check(interrupts(panel, true, false));
		check(!interrupts(panel, false, false) && !interrupts(panel, true, true));
	}
	// A challenge from the online list carries the time it has left, up to thirty seconds.
	for (const auto duration : {1000u, 24001u, 29640u, 30000u})
	{
		panel.timer.total_ms = duration;
		check(interrupts(panel, true, false));
		check(!interrupts(panel, false, false) && !interrupts(panel, true, true));
	}
	panel.timer.total_ms = 30001;
	check(!interrupts(panel, true, false));
	panel.row_count = 0;
	panel.timer.total_ms = 1000;
	check(interrupts(panel, true, false));
	check(!pbd::practice::match_prompt::expired(panel, 24999));
	check(pbd::practice::match_prompt::expired(panel, 25000));
	panel.practice = true;
	check(!interrupts(panel, true, false));
	panel.practice = false;
	panel.timer.present = false;
	check(!interrupts(panel, true, false));
}

PBD_TEST(PbdGameOverlay, RightClickBackBelongsToItsPanel)
{
	using namespace pbd::game_overlay;
	snapshot panel;
	panel.visible = true;
	panel.generation = 41;
	panel.back = "Back";
	publish(panel);
	check(request_back() && take_back(41));
	check(!take_back(41));
	check(request_back());
	++panel.generation;
	publish(panel);
	check(!take_back(42) && !take_back(41));
	check(request_back() && !take_back(41) && take_back(42));
	panel.practice = true;
	publish(panel);
	check(!request_back());
	panel.practice = false;
	panel.back.clear();
	publish(panel);
	check(!can_go_back(panel) && !request_back());
	publish(snapshot{});
	check(!request_back());
}

// rank=: the settled rank change on Set complete, its words and its place in the panel.
PBD_TEST(PbdGameOverlay, SetCompleteShowsTheSettledRankChange)
{
	using namespace pbd::game_overlay;
	const std::string over = "PBD-MENU-1\ngeneration=4\nvisible=1\ntitle=Set%20complete\nscore=2|LRL|A|B\nsubtitle=A%20wins\n";
	const auto parse_rank = [&](const std::string& value)
	{
		return parse(over + "rank=" + value + "\n");
	};
	const auto up = parse_rank("up|11|1216|+11");
	check(up.value && up.value->rank == rank_result{rank_change::up, 11, 1216, 11});
	const auto down = parse_rank("down|10|1190|-9");
	check(down.value && down.value->rank == rank_result{rank_change::down, 10, 1190, -9});
	const auto placed = parse_rank("attained|0|650|0");
	check(placed.value && placed.value->rank == rank_result{rank_change::attained, 0, 650, 0});
	check(parse_rank("up|34|99999|9999").value && parse_rank("up|34|2400|11").value->rank.change == 11);
	// A panel without the key has no rank change.
	check(parse(over).value->rank.kind == rank_change::none);
	for (const auto bad : {"promoted|11|1216|11", "up|35|1216|11", "up|11|100000|11", "up|11|1216|10000", "up|11|1216|--1", "up|11|1216|",
			 "up|11|1216", "up|11|1216|1|x", "up|x|1216|1", "UP|11|1216|1", "up|11|-5|1", "up|11|1216|+"})
		check(parse_rank(bad).error == "bad_rank");
	check(parse(over + "rank=up|11|1216|11\nrank=up|11|1216|11\n").error == "bad_rank");

	// The selection card replaces the panel and draws none of it.
	const auto card = selection_card(*parse(over + "rank=up|11|1216|11\n").value);
	check(card.rank.kind == rank_change::none);
}

PBD_TEST(PbdGameOverlay, ChoicesLeavePendingAndInterruptedEventsAlone)
{
	using namespace pbd::game_overlay;
	const pbd::test::temporary_directory work;
	const auto& directory = work.path;
	const auto read_event = [&](const char* file)
	{
		std::ifstream input(directory / file, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>{input}, {});
	};
	snapshot panel{};
	panel.generation = 12;
	panel.selected = 1;
	event_writer first;
	check(first.publish(directory, panel, "confirm"));
	std::ofstream(directory / "event-12-2.pbd.tmp") << "partial";
	event_writer restarted;
	panel.selected = 0;
	check(restarted.publish(directory, panel, "back"));
	check(read_event("event-12-1.pbd") == "PBD-EVENT-1\ngeneration=12\nserial=1\naction=confirm\nselected=1\n");
	check(read_event("event-12-2.pbd.tmp") == "partial");
	check(!std::filesystem::exists(directory / "event-12-2.pbd"));
	check(read_event("event-12-3.pbd") == "PBD-EVENT-1\ngeneration=12\nserial=3\naction=back\nselected=0\n");
	check(!std::filesystem::exists(directory / "event-12-3.pbd.tmp"));

	for (int serial = 4; serial <= 7; ++serial)
		std::ofstream(directory / ("event-12-" + std::to_string(serial) + ".pbd")) << "pending";
	check(!restarted.publish(directory, panel, "back"));
	check(!std::filesystem::exists(directory / "event-12-8.pbd"));
	check(restarted.publish(directory, panel, "confirm"));
	check(read_event("event-12-8.pbd") == "PBD-EVENT-1\ngeneration=12\nserial=8\naction=confirm\nselected=0\n");
}

// The latch reads a rank's badge from the launcher's folder: rank_NN.png, a PNG of at most 2 MiB, or nothing.
PBD_TEST(PbdGameOverlay, RankBadgeFromTheLaunchersFolder)
{
	using namespace pbd::game_overlay;
	const pbd::test::temporary_directory work;
	const auto& directory = work.path;
	const auto write = [&](const std::string& name, const std::string& bytes)
	{
		std::ofstream file(directory / name, std::ios::binary);
		file << bytes;
	};
	const std::string png = std::string("\x89PNG\r\n\x1a\n") + std::string(25, 'x');
	write("rank_11.png", png);
	write("rank_03.png", png);
	write("rank_12.png", "GIF89a" + std::string(40, 'x'));
	write("rank_13.png", png.substr(0, 8));
	{
		const auto badge = read_rank_badge(directory, 11);
		check(badge && badge->size() == 33 && (*badge)[1] == 'P');
		check(read_rank_badge(directory, 3) && !read_rank_badge(directory, 30));
		check(!read_rank_badge(directory, 12) && !read_rank_badge(directory, 13) && !read_rank_badge(directory, 35));
		check(!read_rank_badge({}, 11) && !read_rank_badge(std::filesystem::path("rank-badges"), 11));
	}
}

// PBD_RANK_NAMES: the launcher's rank names in index order, joined with '|'. A list that breaks a rule gives no names at all,
// and a plate without its badge then draws no words.
PBD_TEST(PbdGameOverlay, RankNamesFromTheLauncher)
{
	using namespace pbd::game_overlay;
	const auto names = parse_rank_names("zero|one|two words");
	check(names.size() == 3 && names[0] == "zero" && names[1] == "one" && names[2] == "two words");
	// At most one name for each of the game's ranks.
	std::string every = "r0";
	for (std::uint32_t rank = 1; rank < pbd::game_profile::rank_count; ++rank)
		every += "|r" + std::to_string(rank);
	const auto all = parse_rank_names(every);
	check(all.size() == pbd::game_profile::rank_count && all.front() == "r0" && all.back() == "r36");
	check(parse_rank_names(every + "|r37").empty());
	// Each name is 1 to 24 printable ASCII bytes.
	check(parse_rank_names(std::string(24, 'x')).size() == 1 && parse_rank_names(std::string(25, 'x')).empty());
	for (const auto bad : {"zero||two", "zero|one|", "|one", "zero|\tone", "zero|caf\xC3\xA9"})
		check(parse_rank_names(bad).empty(), bad);
	// An absent switch reads as an empty list: no names.
	check(parse_rank_names("").empty());
}

// The Ranked notices' golden files (ranked-notices-1): the launcher writes these bytes from the same panels, and the game reads
// them back as these values.
namespace
{
	// __FILE__ is relative to the repository when the build compiles relative paths, and the tests run from the build output
	// folder, so the fixture is looked up from the working folder and each folder above it.
	std::string notice_fixture(std::string_view name)
	{
		const auto relative = std::filesystem::path(__FILE__).parent_path() / "fixtures" / "notices" / name;
		for (auto folder = std::filesystem::current_path();; folder = folder.parent_path())
		{
			if (std::ifstream file(folder / relative, std::ios::binary); file)
				return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
			if (folder == folder.parent_path())
				pbd::test::fail(relative.string() + " could not be opened", __FILE__, __LINE__);
		}
	}
	pbd::game_overlay::snapshot notice_panel(std::string_view name)
	{
		auto parsed = pbd::game_overlay::parse(notice_fixture(name));
		check(parsed.value, "fixtures/notices/" + std::string(name) + " " + parsed.error);
		return std::move(*parsed.value);
	}
} // namespace

PBD_TEST(PbdGameOverlay, TheLaunchersNoticesReadAsItWritesThem)
{
	using namespace pbd::game_overlay;
	{
		const auto panel = notice_panel("set-complete-placing-flip.pbd");
		check(panel.kind == panel_kind::post_set && panel.command_serial == 7 && panel.you == 'L' && panel.title == "YOU WIN");
		check(panel.placement == placing{true, 2, 3, 5});
		check(panel.rival == "Koi wants a rematch" && panel.link == link_line{true, 4, "Smooth \xC2\xB7 38 ms"});
		check(panel.row_count == 2 && panel.rows[1].label == "NEXT OPPONENT" && panel.score.left == "Ant P" && panel.score.games == "LRL");
		check(panel.rank.kind == rank_change::none && !panel.countdown_row && !panel.card.present && !panel.placement_pill);
	}
	{
		const auto panel = notice_panel("between-games-ranked.pbd");
		check(panel.kind == panel_kind::menu && panel.you == 'R' && panel.row_count == 3 && panel.rows[1].label == "REMATCH \xC2\xB7 RANDOM STAGE");
		check(panel.timer.present && panel.timer.total_ms == 15000 && panel.timer.detail == "Koi is choosing");
		check(panel.rival == "Koi is choosing" && panel.countdown_row == 0u && !panel.placement.present && !panel.link.present);
	}
	{
		const auto panel = notice_panel("challenger-ranked-placing.pbd");
		check(panel.kind == panel_kind::challenger && panel.timer.present && panel.timer.total_ms == 15000 && panel.countdown_row == 0u);
		check(panel.card.present && panel.card.character == "FIGHTER ALPHA-1" && panel.card.name == "Koi");
		check(panel.card.shown == plate{plate::kind::rank, 15, 0, 0});
		check(panel.ping == ping_line{true, 2, 142} && panel.placement_pill);
		check(panel.rows[1].help == "No penalty. Only missed matches pause Ranked.");
		check(panel.subtitle == "Koi \xC2\xB7 Fighter Alpha-1");
	}
	{
		const auto panel = notice_panel("set-complete-same.pbd");
		check(panel.rank == rank_result{rank_change::same, 15, 1301, 9} && !panel.placement.present);
	}
	// The same panels with CRLF line ends read the same.
	auto crlf = notice_fixture("set-complete-placing-flip.pbd");
	for (std::size_t at = crlf.find('\n'); at != std::string::npos; at = crlf.find('\n', at + 2))
		crlf.insert(at, 1, '\r');
	check(parse(crlf).value && parse(crlf).value->placement == placing{true, 2, 3, 5});
}

// Each notice key: its limits, the kind and keys it needs, and that it is accepted once.
PBD_TEST(PbdGameOverlay, EachNoticeKeyIsCheckedAndTakenOnce)
{
	using namespace pbd::game_overlay;
	const std::string set = "PBD-MENU-1\ngeneration=4\nvisible=1\nkind=post_set\ntitle=YOU%20WIN\nrow=1|REMATCH|\nrow=1|NEXT%20OPPONENT|\nscore=2|LL|A|B\n";
	const auto error = [&](const std::string& lines, const std::string& head = {})
	{
		return parse((head.empty() ? set : head) + lines).error;
	};
	// placing=<before>|<after>|<total>: 1..10 sets, before <= after <= total, one set at most between them; post_set and you=.
	for (const auto good : {"0|0|5", "2|3|5", "4|4|4", "9|10|10", "0|1|1"})
		check(error("you=L\nplacing=" + std::string(good) + "\n").empty(), good);
	for (const auto bad : {"0|0|0", "0|0|11", "3|2|5", "2|4|5", "5|6|5", "1|1", "1|1|1|1", "x|1|5", "-1|0|5", "1|2|"})
		check(error("you=L\nplacing=" + std::string(bad) + "\n") == "bad_placing", bad);
	check(error("placing=2|3|5\n") == "bad_placing" && error("you=L\nplacing=2|3|5\nplacing=2|3|5\n") == "bad_placing");
	const std::string menu = "PBD-MENU-1\ngeneration=4\nvisible=1\nkind=menu\ntitle=NEXT%20GAME\nrow=1|REMATCH|\nscore=2|L|A|B\nyou=L\n";
	check(error("placing=2|3|5\n", menu) == "bad_placing");
	// rival=: 1..80 bytes, with you= (or on a challenger).
	check(error("you=R\nrival=Koi%20left\n").empty() && error("rival=Koi%20left\n") == "bad_rival");
	check(error("you=R\nrival=\n") == "bad_rival" && error("you=R\nrival=" + std::string(81, 'x') + "\n") == "bad_rival");
	check(error("you=R\nrival=" + std::string(80, 'x') + "\n").empty() && error("you=R\nrival=a\nrival=b\n") == "bad_rival");
	// link=<bars 0..4>|<words>: post_set only.
	check(error("link=0|Rough%20%C2%B7%20try%20a%20wired%20connection\n").empty() && error("link=4|Smooth\n", menu) == "bad_link");
	for (const auto bad : {"5|Smooth", "4|", "4", "x|Smooth", "4|Smooth|x"})
		check(error("link=" + std::string(bad) + "\n") == "bad_link", bad);
	check(error("link=1|" + std::string(49, 'x') + "\n") == "bad_link" && error("link=1|" + std::string(48, 'x') + "\n").empty());
	// countdown_row=: needs timer= and a row it names.
	const std::string timer = "timer=5|15000|Rematch||0\n";
	check(error(timer + "countdown_row=1\n").empty() && error(timer + "countdown_row=2\n") == "bad_countdown_row");
	check(error("countdown_row=0\n") == "bad_countdown_row" && error(timer + "countdown_row=x\n") == "bad_countdown_row");
	// card=, ping= and pill=: a challenger's only.
	const std::string challenger = "PBD-MENU-1\ngeneration=4\nvisible=1\nkind=challenger\ntitle=A%20NEW%20CHALLENGER\nrow=1|JOIN%20BATTLE|\n";
	const auto card_of = [&](const std::string& value)
	{
		return parse(challenger + "card=" + value + "\n");
	};
	check(card_of("BRAVO|Ant|p2/5").value->card.shown == plate{plate::kind::placing, 0, 2, 5});
	check(card_of("|Ant|-").value->card.shown == plate{} && card_of("|Ant|-").value->card.character.empty());
	check(card_of("ALPHA|Ant|r0").value->card.shown == plate{plate::kind::rank, 0, 0, 0});
	for (const auto bad : {"BRAVO||r1", "BRAVO|Ant", "BRAVO|Ant|r35", "BRAVO|Ant|p6/5", "BRAVO|Ant|p1/11", "BRAVO|Ant|p1/0", "BRAVO|Ant|x", "BRAVO|Ant|r",
			 "BRAVO|Ant|p1", "BRAVO|Ant|", "BRAVO%C3%A9|Ant|r1"})
		check(card_of(bad).error == "bad_card", bad);
	check(card_of(std::string(25, 'X') + "|Ant|r1").error == "bad_card" && card_of(std::string(24, 'X') + "|Ant|r1").value);
	check(card_of("BRAVO|" + std::string(49, 'x') + "|r1").error == "bad_card");
	check(error("card=BRAVO|Ant|r1\n") == "bad_card");
	check(parse(challenger + "ping=3|96\n").value->ping == ping_line{true, 3, 96});
	for (const auto bad : {"0|96", "5|96", "3|10000", "3", "3|x"})
		check(parse(challenger + "ping=" + std::string(bad) + "\n").error == "bad_ping", bad);
	check(error("ping=2|142\n") == "bad_ping");
	check(parse(challenger + "pill=placement\n").value->placement_pill && parse(challenger + "pill=ranked\n").error == "bad_pill");
	check(error("pill=placement\n") == "bad_pill" && parse(challenger + "rival=Waiting%20for%20Koi\n").value->rival == "Waiting for Koi");
	// rank=same, and the selection card draws none of the notices.
	check(error("rank=same|15|1301|9\n").empty());
	const auto full = notice_panel("set-complete-placing-flip.pbd");
	const auto card = selection_card(full);
	check(!card.placement.present && card.rival.empty() && !card.link.present && !card.countdown_row && !card.card.present && !card.placement_pill);
}

PBD_TEST(PbdGameOverlay, ReadsPanelRowsAndRejectsExtraFields)
{
	using namespace pbd::game_overlay;
	const auto good = parse(
		"PBD-MENU-1\n"
		"generation=12\nvisible=1\nkind=drawer\nselected=1\nclose=1\n"
		"title=Change%20Fighter\nsubtitle=Next%20game\nconfirm=Choose\nback=Back\n"
		"row=1|Stay|Keep%20Fighter%20A\nrow=1|Choose|Open%20character%20select\n");
	check(good.value);
	check(good.value->generation == 12);
	check(good.value->kind == panel_kind::drawer);
	check(good.value->selected == 1);
	check(good.value->rows[1].detail == "Open character select");

	for (const auto kind : {"menu", "drawer", "prompt", "text", "challenger"})
		check(parse("PBD-MENU-1\ngeneration=1\nvisible=1\nkind=" + std::string(kind) + "\ntitle=Panel\n").value, kind);
	// The prompt bar uses the glyph family from Practice.
	check(parse("PBD-MENU-1\ngeneration=1\nvisible=1\nglyphs=xbox\ntitle=Panel\n").error == "unknown_key");

	std::string full = "PBD-MENU-1\ngeneration=2\nvisible=1\ntitle=Full\nselected=7\n";
	for (std::size_t i = 0; i < max_file_rows; i++)
		full += "row=1|Row|Detail\n";
	check(parse(full).value && parse(full).value->row_count == max_file_rows);
	full += "row=1|Extra|Rejected\n";
	check(!parse(full).value);

	check(!parse("PBD-MENU-1\ngeneration=1\nvisible=1\ntitle=x\nselected=1\nrow=1|Only|\n").value);
	check(!parse("PBD-MENU-1\ngeneration=1\nvisible=1\ntitle=bad%0Atext\n").value);
	check(!parse("PBD-MENU-1\ngeneration=1\nvisible=1\ntitle=bad%ZZtext\n").value);
	check(!parse("PBD-MENU-1\ngeneration=1\ngeneration=2\nvisible=0\n").value);
	check(!parse("PBD-MENU-1\ngeneration=1\nvisible=0\nunknown=1\n").value);
	check(!parse(std::string(max_file_bytes + 1, 'x')).value);
	const auto hidden = parse("PBD-MENU-1\ngeneration=9\nvisible=0\nkind=text\n");
	check(hidden.value && !hidden.value->visible && hidden.value->title.empty());

	publish(*good.value);
	const auto copy = load();
	check(copy.generation == 12 && copy.title == "Change Fighter");
}

PBD_TEST(PbdGameOverlay, TheScoreEndsAtTheWinningGame)
{
	using namespace pbd::game_overlay;
	const auto with_score = [](std::string_view value)
	{
		return parse("PBD-MENU-1\ngeneration=3\nvisible=1\ntitle=You%20win%20game%201\nrow=1|Rematch|07\nscore=" +
					 std::string(value) + "\n");
	};
	const auto between = with_score("2|L|Ant|Koi");
	check(between.value &&
		  between.value->score.present &&
		  between.value->score.first_to == 2 &&
		  between.value->score.games == "L");
	check(between.value->score.left == "Ant" && between.value->score.right == "Koi");
	check(between.value->score.wins(false) == 1 && between.value->score.wins(true) == 0);
	const auto over = with_score("2|LRL|Ant|Koi%20II");
	check(over.value &&
		  over.value->score.wins(false) == 2 &&
		  over.value->score.wins(true) == 1 &&
		  over.value->score.right == "Koi II");
	check(with_score("1||A|B").value && with_score("10|LLLLLLLLLRRRRRRRRR|A|B").value);
	check(with_score("10|LLLLLLLLLRRRRRRRRRL|A|B").value);
	for (const auto bad : {"0||A|B", "11||A|B", "2|LLR|A|B", "2|RRL|A|B", "2|LX|A|B",
			 "2|l|A|B", "2|L|A", "2|L||B", "2|L|A|",
			 "2|L|A%0A|B", "x|L|A|B", "2|L|A|B|C"})
		check(!with_score(bad).value, bad);
	check(!parse("PBD-MENU-1\ngeneration=3\nvisible=1\ntitle=T\nscore=1||A|B\nscore=1||A|B\n").value);
	check(!parse("PBD-MENU-1\ngeneration=3\nvisible=1\ntitle=T\n").value->score.present);
	// The score belongs to the panel behind the card.
	check(!selection_card(*over.value).score.present);
}

PBD_TEST(PbdGameOverlay, TheHighlightFollowsThePlayerUntilTheChoicesChange)
{
	using namespace pbd::game_overlay;
	const auto panel = [](std::string_view rematch_detail, std::string_view selected,
						   std::string_view second_label = "Return%20to%20Lobby")
	{
		return *parse("PBD-MENU-1\ngeneration=5\nvisible=1\ntitle=You%20win%20game%201\nselected=" +
					  std::string(selected) +
					  "\nrow=1|Rematch|" +
					  std::string(rematch_detail) + "\nrow=1|" + std::string(second_label) + "|\nscore=2|L|Ant|Koi\n")
		            .value;
	};
	auto shown = panel("07", "0");
	shown.selected = 1;
	const auto tick = panel("06", "0");
	check(continues(shown, tick) && republished_highlight(shown, 0, tick) == 1);
	// A new selected row overrides the player's local choice.
	check(republished_highlight(shown, 0, panel("06", "1")) == 1 &&
		  republished_highlight(shown, 1, panel("06", "0")) == 0);
	const auto relabelled = panel("06", "0", "Leave");
	check(!continues(shown, relabelled) && republished_highlight(shown, 0, relabelled) == 0);
	auto one_row = tick;
	one_row.row_count = 1;
	check(!continues(shown, one_row));
	auto drawer_kind = tick;
	drawer_kind.kind = panel_kind::drawer;
	check(!continues(shown, drawer_kind));
	auto hidden_panel = shown;
	hidden_panel.visible = false;
	check(!continues(hidden_panel, tick) && republished_highlight(hidden_panel, 0, tick) == 0);
	auto disabled = tick;
	disabled.rows[1].enabled = false;
	check(!continues(shown, disabled) && republished_highlight(shown, 0, disabled) == 0);
	check(!continues(selection_card(shown), tick) && !continues(shown, selection_card(tick)));
}

PBD_TEST(PbdGameOverlay, LobbyFieldsRespectTheirLimitsAndRequiredScore)
{
	using namespace pbd::game_overlay;
	const std::string head = "PBD-MENU-1\ngeneration=4\nvisible=1\ntitle=You%20lose%20game%202\n";
	const std::string score = "score=2|LR|Koi|Ant\n";
	const auto panel = parse(head + score +
							 "row=1|Rematch|Same%20stage|Game%203%20with%20the%20same%20fighters"
							 "%20on%20the%20same%20stage.\n" +
							 "row=1|Rematch%20with%20random%20stage|Random%20stage\n" +
							 "fighters=Fighter%20A|Fighter%20B\nyou=R\n"
							 "timer=1800000010000|10000|Rematch%20in|Koi%20is%20choosing|0\n" +
							 "status=Waiting%20for%20%7Bcross%7D\n"
							 "next=Stays%20on%20for%20the%20next%20set|Back%20of%20the%20line\n");
	check(panel.value);
	const auto& value = *panel.value;
	check(value.rows[0].detail == "Same stage" &&
		  value.rows[0].help == "Game 3 with the same fighters on the same stage.");
	check(value.rows[1].detail == "Random stage" && value.rows[1].help.empty());
	check(value.fighters[0] == "Fighter A" && value.fighters[1] == "Fighter B" && value.you == 'R');
	check(value.timer.present && value.timer.deadline_ms == 1800000010000ull && value.timer.total_ms == 10000);
	check(value.timer.title == "Rematch in" && value.timer.detail == "Koi is choosing" && !value.timer.ready);
	check(value.status == "Waiting for {cross}" &&
		  value.next[0] == "Stays on for the next set" &&
		  value.next[1] == "Back of the line");
	check(!value.chosen && !value.question.present && !value.game_count);
	const auto error = [&](const std::string& lines, bool with_score = true)
	{
		return parse(head + (with_score ? score : "") + lines).error;
	};
	check(error("row=1|A|B|C|D\n") == "bad_row" &&
		  error("row=1|A\n") == "bad_row" &&
		  error("row=2|A|B\n") == "bad_row");
	check(error("row=1|A|B|" + std::string(161, 'x') + "\n") == "bad_row_text" &&
		  error("row=1||B\n") == "bad_row_text");
	check(error("fighters=" + std::string(33, 'x') + "|B\n") == "bad_fighters" &&
		  error("fighters=A\n") == "bad_fighters");
	check(error("fighters=A|B\nfighters=A|B\n") == "bad_fighters" && error("fighters=|\n").empty());
	check(error("you=X\n") == "bad_you" && error("you=L\n").empty());
	check(error("timer=0|10000|T||0\n") == "bad_timer" && error("timer=5|0|T||0\n") == "bad_timer");
	check(error("timer=5|600001|T||0\n") == "bad_timer" && error("timer=5|600000|T||0\n").empty());
	check(error("timer=5|10|||0\n") == "bad_timer" &&
		  error("timer=5|10|T||2\n") == "bad_timer" &&
		  error("timer=5|10|T|\n") == "bad_timer");
	check(error("timer=5|10|" + std::string(41, 'x') + "||1\n") == "bad_timer" &&
		  error("timer=5|10|T|" + std::string(65, 'x') + "|1\n") == "bad_timer");
	check(error("status=" + std::string(161, 'x') + "\n") == "bad_status");
	check(error("next=" + std::string(49, 'x') + "|B\n") == "bad_next");
	for (const auto key : {"fighters=A|B\n", "you=L\n", "next=A|B\n", "game=1|L|3|0|Stage\n"})
		check(error(key, false) == "missing_score", key);
	// A chosen row belongs to the waiting screen, where the buttons are disabled.
	check(error("row=0|Rematch|Your%20choice\nrow=0|Exit|\nchosen=0\n").empty());
	check(error("row=0|Rematch|Your%20choice\nrow=1|Exit|\nchosen=0\n").empty());
	check(error("row=1|Rematch|Your%20choice\nrow=0|Exit|\nchosen=0\n") == "bad_chosen");
	check(error("row=0|Rematch|\nchosen=1\n") == "bad_chosen" && error("chosen=x\n") == "bad_chosen");
	// The dialog shows its own answers over the disabled rows of the underlying menu.
	const auto question = parse(head + "dialog=Return%20to%20Lobby%3F|You%20forfeit%20the%20set.\n"
									   "row=1|Return%20to%20Lobby|\nrow=1|Back|\n" +
								"base=1|Rematch|Same%20stage\nbase=0|Exit|Forfeits\nselected=1\n");
	check(question.value &&
		  question.value->question.present &&
		  question.value->question.message == "Return to Lobby?");
	check(question.value->base_count == 2 &&
		  question.value->base[1].label == "Exit" &&
		  !question.value->base[1].enabled);
	check(error("base=1|Rematch|\n") == "bad_base" &&
		  error("dialog=|x\n") == "bad_dialog" &&
		  error("dialog=x\n") == "bad_dialog");
	std::string nine_bases = "dialog=Q|\nrow=1|A|\n";
	for (int i = 0; i < 9; i++)
		nine_bases += "base=1|B|\n";
	check(error(nine_bases) == "bad_base");
}

PBD_TEST(PbdGameOverlay, DrawsRepeatTheGameNumberWithoutChangingTheScore)
{
	using namespace pbd::game_overlay;
	// A drawn game keeps its number. Only the winners contribute to the set score.
	const std::string over = "PBD-MENU-1\ngeneration=4\nvisible=1\ntitle=Set%20complete\nscore=2|LRR|A|B\n";
	const auto games = parse(over + "game=1|L|2|1|Stage%20A\ngame=2|D|3|3|Stage%20B\n"
									"game=2|R|2|0|Stage%20B\ngame=3|R|2|1|Stage%20B\n");
	check(games.value &&
		  games.value->game_count == 4 &&
		  games.value->games[1].winner == 'D' &&
		  games.value->games[3].stage == "Stage B");
	check(parse(over + "game=1|L|2|1|S\ngame=3|R|2|0|S\ngame=3|R|2|1|S\n").error == "bad_game");
	check(parse(over + "game=1|L|2|1|S\ngame=2|L|2|0|S\ngame=3|R|2|1|S\n").error == "bad_game");
	check(parse(over + "game=1|L|2|1|S\ngame=2|R|2|0|S\n").error == "bad_game");
	check(parse(over + "game=1|L|1|2|S\ngame=2|R|2|0|S\ngame=3|R|2|1|S\n").error == "bad_game");
	check(parse(over + "game=1|X|2|1|S\n").error == "bad_game" &&
		  parse(over + "game=1|L|10|1|S\n").error == "bad_game");
	check(parse(over + "game=1|L|2|1|" + std::string(41, 'x') + "\n").error == "bad_game");
}

PBD_TEST(PbdGameOverlay, TheTimerRoundsSecondsUpAndStopsAtZero)
{
	using namespace pbd::game_overlay;
	countdown band;
	band.present = true;
	band.deadline_ms = 100000;
	band.total_ms = 10000;
	check(countdown_at(band, 90000).seconds == 10 && countdown_at(band, 90000).share == 1.f);
	check(countdown_at(band, 93001).seconds == 7 &&
		  countdown_at(band, 93000).seconds == 7 &&
		  countdown_at(band, 92999).seconds == 8);
	check(countdown_at(band, 95000).share == .5f &&
		  countdown_at(band, 100000).seconds == 0 &&
		  countdown_at(band, 100000).share == 0.f);
	check(countdown_at(band, 200000).seconds == 0 && countdown_at(band, 80000).share == 1.f);
	band.total_ms = 600000;
	band.deadline_ms = 700000;
	check(countdown_at(band, 100000).seconds == 99);
	band.deadline_ms = UINT64_MAX;
	check(countdown_at(band, 0).seconds == 99);
}

PBD_TEST(PbdGameOverlay, TimerAndStatusUpdatesKeepTheCurrentChoice)
{
	using namespace pbd::game_overlay;
	const auto panel_of = [](const std::string& lines)
	{
		return *parse("PBD-MENU-1\ngeneration=4\nvisible=1\ntitle=T\n" + lines).value;
	};
	const std::string rows = "row=1|Rematch|Same%20stage\nrow=1|Exit|\n";
	auto shown = panel_of(rows + "timer=5000|10000|Rematch%20in|O%20is%20choosing|0\n");
	shown.selected = 1;
	const auto ready = panel_of(rows + "timer=5000|10000|Rematch%20in|O%20is%20ready|1\n");
	check(continues(shown, ready) && republished_highlight(shown, 0, ready) == 1);
	const auto waiting = panel_of("row=0|Rematch|Your%20choice\nrow=0|Exit|\nchosen=0\nstatus=Waiting\n");
	check(!continues(shown, waiting));
	const auto status = panel_of("row=0|Rematch|Your%20choice\nrow=0|Exit|\nchosen=0\nstatus=O%20is%20ready\n");
	check(continues(waiting, status));
}

PBD_TEST(PbdGameOverlay, ASelectionCardClearsThePreviousPanel)
{
	using namespace pbd::game_overlay;
	const auto everything = parse("PBD-MENU-1\ngeneration=4\nvisible=1\ntitle=Set%20complete\n"
								  "score=1|L|A|B\nfighters=X|Y\nyou=L\n"
								  "timer=5|10|T||0\nstatus=S\nnext=N|M\n"
								  "game=1|L|3|0|S\ndialog=Q|D\nrow=1|Yes|\nbase=1|B|\n");
	check(everything.value);
	const auto card = selection_card(*everything.value);
	check(card.selection_transition);
	check(!card.score.present &&
		  card.fighters[0].empty() &&
		  !card.you &&
		  !card.timer.present &&
		  card.status.empty());
	check(!card.question.present &&
		  !card.base_count &&
		  !card.game_count &&
		  card.next[0].empty() &&
		  !card.row_count &&
		  !card.chosen);
}

PBD_TEST(PbdGameOverlay, TheWaitPanelDropsInvalidNamesAndLimitsTheirLength)
{
	namespace modal = pbd::session_wait;
	check(modal::clean_name("").empty() &&
		  modal::clean_name("   ").empty() &&
		  modal::clean_name("  Koi  ") == "Koi");
	check(modal::clean_name("A\tB\x7f"
							"C")
			.empty());
	check(modal::clean_name(std::string(32, 'x')) == std::string(32, 'x'));
	check(modal::clean_name(std::string(40, 'x')) == std::string(29, 'x') + "...");
	std::string accents;
	for (int i = 0; i < 33; i++)
		accents += "\xC3\xA9";
	check(modal::clean_name(accents) == accents.substr(0, 58) + "..." && modal::clean_name("Jos\xC3\xA9") == "Jos\xC3\xA9");
	check(modal::clean_name("bad\xC3").empty() &&
		  modal::clean_name("\xC0\xAF").empty() &&
		  modal::clean_name("\xED\xA0\x80").empty());
	check(modal::clean_name("A\xC2\x85\xE2\x80\xA8\xE2\x80\xA9"
							"B")
			  .empty(),
		"line ends beyond ASCII");
	check(modal::clean_name("\xC2\xA0\xF0\x9F\x98\x80") == "\xC2\xA0\xF0\x9F\x98\x80", "other characters stay");
}

PBD_TEST(PbdGameOverlay, AWaitNeverShowsOnlyTheAsciiLettersOfAName)
{
	namespace modal = pbd::session_wait;
	for (const auto* name : {"Andr\xC3\xA9", "\xE5\xB1\xB1", "bad\xC3", "A\tB", "   "})
		check(modal::title(modal::clean_name(name), false) == "WAITING FOR YOUR OPPONENT");
	check(modal::title(" Koi-9 ", false) == "WAITING FOR KOI-9");
	check(modal::title("Koi", true) == "RECONNECTING");
	check(modal::title(std::string(33, 'w'), false) == "WAITING FOR " + std::string(29, 'W') + "...");
	check(modal::title(std::string(33, 'w') + "\t", false) == "WAITING FOR YOUR OPPONENT");
	check(modal::title(modal::clean_name(std::string(33, 'a')), false) == "WAITING FOR " + std::string(29, 'A') + "...");
}

PBD_TEST(PbdGameOverlay, LeavingASetRequiresAnotherPressAfterTheWait)
{
	namespace modal = pbd::session_wait;
	check(modal::show_after.count() == 500 && modal::leave_after.count() == 30);

	check(modal::elapsed(0) == "0:00" &&
		  modal::elapsed(12) == "0:12" &&
		  modal::elapsed(65) == "1:05" &&
		  modal::elapsed(720) == "12:00");
	check(!modal::leave_open(29, modal::leave_kind::set) && modal::leave_open(30, modal::leave_kind::set));
	check(!modal::leave_open(9, modal::leave_kind::set, 10) && modal::leave_open(10, modal::leave_kind::set, 10));
	check(!modal::leave_open(300, modal::leave_kind::none));

	// A player holding Circle when Leave appears must release it before the two seconds can start.
	using std::chrono::milliseconds;
	constexpr std::uint16_t circle = modal::leave_button, cross_button = pbd::pad_bits::cross;
	auto read = modal::read_leave(milliseconds(29999), modal::leave_kind::set, circle, {});
	check(!read.offered && !read.chosen);
	read = modal::read_leave(milliseconds(30000), modal::leave_kind::set, circle, read);
	check(read.offered && !read.chosen && !read.released);
	read = modal::read_leave(milliseconds(30005), modal::leave_kind::set, circle, read);
	check(read.offered && !read.chosen);
	read = modal::read_leave(milliseconds(30010), modal::leave_kind::set, 0, read);
	check(read.offered && !read.chosen && read.released);
	read = modal::read_leave(milliseconds(30015), modal::leave_kind::set, circle | cross_button, read);
	check(!read.chosen && read.held_ms == 0);
	read = modal::read_leave(milliseconds(32015), modal::leave_kind::set, circle | cross_button, read);
	check(read.chosen);
	check(!modal::read_leave(milliseconds(32020), modal::leave_kind::set, cross_button, read).chosen);
	check(!modal::read_leave(milliseconds(90000), modal::leave_kind::none, circle, read).chosen);
}

PBD_TEST(PbdGameOverlay, ASettingsHandoffDuringTheReadKeepsThePressOutOfThePanel)
{
	using namespace pbd::settings_menu;
	claim().store(true);
	const auto closing = sample_pad([]() noexcept
		{
			claim().store(false);
			return pbd::pad_bits::circle;
		});
	const auto opening = sample_pad([]() noexcept
		{
			claim().store(true);
			return pbd::pad_bits::cross;
		});
	claim().store(false);
	for (const auto sample : {closing, opening})
		check(!pbd::game_overlay::read_claim(false, sample.word, true, false, sample.owned).navigate);
}

PBD_TEST(PbdGameOverlay, SettingsOwnsNavigationAndTheClosingPress)
{
	using namespace pbd::game_overlay;
	using namespace pbd::pad_bits;
	auto panel = read_claim(true, 0, true, false);
	const auto navigate = [&](std::uint16_t pad, bool settings)
	{
		panel = read_claim(panel.ignore_until_release, pad, true, false, settings);
		check(panel.claimed);
		return panel.navigate;
	};
	check(!navigate(up, true) && !navigate(0, true) && !navigate(cross, true));
	check(!navigate(0, true) && !navigate(circle, true));
	check(!navigate(circle, false) && !navigate(0, false));
	check(navigate(cross, false));
}

PBD_TEST(PbdGameOverlay, AHiddenPanelDoesNotExtendTheSettingsClaim)
{
	using namespace pbd::game_overlay;
	using namespace pbd::pad_bits;
	const auto open = read_claim(false, circle, false, false, true);
	const auto closed = read_claim(open.ignore_until_release, circle | left, false, false);
	check(!closed.claimed && !closed.ignore_until_release);
	check(hold_buttons(0, circle | left, closed) == 0);
}

PBD_TEST(PbdGameOverlay, APhysicalMenuButtonIsNeverMaskedAgainAsAMappedAttack)
{
	using namespace pbd;
	const bool active = controllers::settings::active().exchange(false);
	const auto open = settings_menu::legacy_pad_mask(true);
	settings_menu::release_pad(pad_bits::circle);
	const auto closed = settings_menu::legacy_pad_mask();
	controllers::settings::active().store(true);
	const auto mapped = settings_menu::legacy_pad_mask();
	settings_menu::release_pad(0);
	controllers::settings::active().store(active);
	check(open == 0xffff && closed == pad_bits::circle && mapped == 0);
}

PBD_TEST(PbdGameOverlay, ClosingButtonsReleaseIndependentlyBeforeAttackMapping)
{
	using namespace pbd;
	using namespace pbd::pad_bits;
	settings_menu::claim().store(true);
	settings_menu::release_pad(circle | up);
	const auto held = settings_menu::still_down(circle | up | left);
	controllers::state pad{controllers::bit(controllers::circle) | controllers::bit(controllers::square), {-1.f, -1.f}};
	controllers::fold_left_stick(pad);
	controllers::mask_buttons(pad, held);
	const auto first = settings_menu::still_down(circle | left);
	const auto again = settings_menu::still_down(circle | left | up);
	const auto released = settings_menu::still_down(left);
	check(!settings_menu::claimed() && held == (circle | up));
	check(controllers::canonical(pad) == (square | left) && pad.sticks[0] == -1.f && pad.sticks[1] == 0.f);
	check(first == circle && again == circle && !released && !settings_menu::still_down(circle));
}

PBD_TEST(PbdGameOverlay, TheMenuClaimsTheControllerUntilRelease)
{
	using namespace pbd::game_overlay;
	using pbd::pad_bits::cross, pbd::pad_bits::up;
	// The sample that releases the last button also ends the hold. Only the next sample can navigate.
	auto seen = read_claim(true, cross, true, false);
	check(seen.ignore_until_release && seen.claimed && !seen.navigate);
	seen = read_claim(true, 0, true, false);
	check(!seen.ignore_until_release && seen.claimed && !seen.navigate);
	seen = read_claim(true, cross, false, false);
	check(seen.ignore_until_release && seen.claimed && !seen.navigate);
	seen = read_claim(true, 0, false, false);
	check(!seen.ignore_until_release && !seen.claimed && !seen.navigate);
	seen = read_claim(false, cross, true, false);
	check(!seen.ignore_until_release && seen.claimed && seen.navigate);
	seen = read_claim(false, cross, false, false);
	check(!seen.ignore_until_release && !seen.claimed && !seen.navigate);
	// Hidden selection owns the input while the panel waits for the release.
	seen = read_claim(true, cross, true, true);
	check(seen.ignore_until_release && !seen.claimed && !seen.navigate);
	seen = read_claim(true, 0, false, true);
	check(!seen.ignore_until_release && !seen.claimed && !seen.navigate);

	// In a set the launcher can hide the panel before it shows the waiting card.
	check(takes_controller(false, true, false) &&
		  takes_controller(true, true, true) &&
		  takes_controller(true, false, true));
	check(!takes_controller(true, false, false) && !takes_controller(false, false, true));

	// Remember the held buttons even when the launcher closes its menu before the next read.
	check(hold_buttons(0, cross, read_claim(true, cross, false, false)) == cross);
	check(hold_buttons(cross, 0, read_claim(true, 0, false, false)) == cross);
	check(hold_buttons(0, up, read_claim(false, up, true, false)) == up);
	check(hold_buttons(0, up, read_claim(false, up, false, false)) == 0);
	check(hold_buttons(0, cross, read_claim(true, cross, false, true)) == cross);
}

PBD_TEST(PbdGameOverlay, HeldButtonsStayOutOfLocalPlayUntilRelease)
{
	using namespace pbd::game_overlay;
	using pbd::pad_bits::cross, pbd::pad_bits::square, pbd::pad_bits::up;
	// A selector can use the pad while a held button is still blocked in the game.
	const auto admitted = [](std::uint16_t sample, std::uint16_t physical, bool claimed,
							  bool holding, bool selector_owns,
							  std::uint16_t buttons, std::uint16_t word, std::uint16_t left)
	{
		const auto out = accept_local_sample(sample, physical, claimed, holding, selector_owns, buttons);
		return out.word == word && out.buttons == left;
	};
	check(admitted(cross, cross, true, true, false, cross, 0, cross) &&
		  admitted(cross, 0, true, false, false, cross, 0, cross));
	check(admitted(up, cross, false, true, true, cross, up, cross) &&
		  admitted(up, 0, false, false, true, cross, up, 0));
	check(admitted(cross, cross, false, false, false, cross, 0, cross) &&
		  admitted(0, 0, false, false, false, cross, 0, 0));
	check(admitted(cross | up, cross | up, false, false, false, cross, up, cross));
	check(admitted(square, square, false, false, false, 0, square, 0));
	// Settings owns its own closing mask. Earlier navigation must not add buttons to the panel's hold.
	const auto in_menu = [](std::uint16_t sample, bool menu, std::uint16_t buttons,
							 std::uint16_t word, std::uint16_t left)
	{
		const auto out = accept_local_sample(sample, sample, false, false, false, buttons, menu);
		return out.word == word && out.buttons == left;
	};
	check(in_menu(square, true, 0, 0, 0) &&
		  in_menu(square | up, false, square, up, square) &&
		  in_menu(up, false, square, up, 0));
	check(in_menu(cross, true, square, 0, square) &&
		  in_menu(0, false, square | cross, 0, 0) &&
		  in_menu(cross, false, 0, cross, 0));
	check(accept_local_sample(up, cross, false, false, true, 0, true).word == up);
	// Practice may blank both ports. In a set each player executes a frozen sample.
	check(blanks_executed_port(true, false, true) && !blanks_executed_port(false, false, true));
	check(!blanks_executed_port(true, true, false) && !blanks_executed_port(false, true, false));
	check(!blanks_executed_port(true, false, false));
}

PBD_TEST(PbdGameOverlay, AStalePadSampleCannotRepeatTheLastChoice)
{
	using namespace pbd::game_overlay;
	using pbd::pad_bits::cross, pbd::pad_bits::square, pbd::pad_bits::up;
	// The game can read an older sample than the menu. The selector supplies its own word while active.
	struct step
	{
		std::uint16_t pad;
		bool selecting;
		std::uint16_t selector;
		int stale = -1;
	};
	const auto run = [](const std::vector<step>& steps)
	{
		bool ignore_until_release = takes_controller(true, false, true);
		std::uint16_t buttons = 0;
		std::vector<std::uint16_t> filtered;
		for (const auto& at : steps)
		{
			const auto claim = read_claim(ignore_until_release, at.pad, false, at.selecting);
			ignore_until_release = claim.ignore_until_release;
			buttons = hold_buttons(buttons, at.pad, claim);
			const auto physical = at.stale < 0 ? at.pad : static_cast<std::uint16_t>(at.stale);
			const auto admit = accept_local_sample(at.selecting ? at.selector : physical, physical, claim.claimed,
				ignore_until_release, at.selecting, buttons);
			buttons = admit.buttons;
			filtered.push_back(admit.word);
		}
		return std::make_pair(filtered, ignore_until_release);
	};

	// The press after release belongs to the player.
	auto result = run({{cross, false, 0}, {cross, false, 0}, {cross | up, false, 0}, {0, false, 0}, {cross, false, 0}});
	check((result.first == std::vector<std::uint16_t>{0, 0, 0, 0, cross}) && !result.second);

	// The pad has seen the release but the game can still have the earlier press.
	result = run({{cross, false, 0}, {0, false, 0, cross}, {0, false, 0, cross}, {up, false, 0}, {cross, false, 0}});
	check((result.first == std::vector<std::uint16_t>{0, 0, 0, up, cross}) && !result.second);
	result = run({{cross, false, 0}, {0, false, 0, cross | up}, {cross, false, 0}});
	check((result.first == std::vector<std::uint16_t>{0, up, 0}) && !result.second);

	// Releasing Cross during selection makes the next press available to the game.
	result = run({{cross, true, up}, {cross, true, 0}, {0, true, up}, {square, true, cross}, {square, true, 0},
		{square, false, 0}});
	check((result.first == std::vector<std::uint16_t>{up, 0, up, cross, 0, square}) && !result.second);

	// A fixed set can hold Cross through selection into the first battle frames.
	result = run({{cross, true, up}, {cross, true, 0}, {cross, true, cross}, {cross, false, 0},
		{cross | square, false, 0},
		{0, false, 0}, {square, false, 0}});
	check((result.first == std::vector<std::uint16_t>{up, 0, cross, 0, 0, 0, square}) && !result.second);

	// An older sample on the first battle frame must not start an attack.
	result = run({{cross, true, up}, {cross | square, false, 0}, {0, false, 0, cross | square}, {0, false, 0, square},
		{0, false, 0}, {square, false, 0}});
	check((result.first == std::vector<std::uint16_t>{up, 0, 0, 0, 0, square}) && !result.second);
}

PBD_TEST(PbdGameOverlay, PracticeRowsDrawOnlyInTheirOwnView)
{
	using namespace pbd::game_overlay;
	snapshot practice_panel;
	practice_panel.practice = true;
	practice_panel.visible = true;
	practice_panel.generation = 7;
	practice_panel.title = "PRACTICE";
	check(choose_draw(practice_panel, true, 7) == menu_draw::practice);
	// A Practice panel can outlive the view that owns it.
	check(choose_draw(practice_panel, false, 7) == menu_draw::hidden);
	// The next panel can arrive before its view.
	check(choose_draw(practice_panel, true, 6) == menu_draw::hidden);
	practice_panel.visible = false;
	check(choose_draw(practice_panel, true, 7) == menu_draw::hidden);

	snapshot launcher_panel =
		parse("PBD-MENU-1\ngeneration=7\nvisible=1\ntitle=Rematch\nrow=1|Yes|Play%20again\n").value.value();
	check(!launcher_panel.practice);
	check(choose_draw(launcher_panel, false, 0) == menu_draw::lobby);
	check(choose_draw(launcher_panel, true, 7) == menu_draw::lobby);
	launcher_panel.generation = 0;
	check(choose_draw(launcher_panel, false, 0) == menu_draw::hidden);
	check(choose_draw(snapshot{}, true, 0) == menu_draw::hidden);
}
