#include "pbd_test_directory.h"
#include "test_switches.h"
#include "Emu/System.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"

#include <filesystem>
#include <fstream>
#include <string>

PBD_TEST(PbdBootStop, ADirectoryIsNotAStopFile)
{
	const pbd::test::temporary_directory directory;
	const pbd::test::test_switches switches{{"PBD_STOP_FILE", pbd::env::to_utf8(directory.path)}};
	pbd::stop_request::session_file reader;
	reader.name(directory.path);
	reader.look();
	pbd::test::check(!reader.written() && !pbd::stop_request::requested());
}

#ifdef _WIN32
namespace
{
	// The launcher's STOP flag in a fresh folder, named outside the ANSI code page. PBD_STOP_FILE names it until the test ends;
	// the flag itself exists only once request() writes it.
	struct launcher_stop
	{
		const pbd::test::temporary_directory directory;
		const std::filesystem::path flag = directory.path / L"STOP-中文.flag";
		pbd::test::test_switches switches;

		launcher_stop()
		{
			switches.set("PBD_STOP_FILE", pbd::env::to_utf8(flag));
		}
		~launcher_stop()
		{
			// Leave the process as after any boot whose session took STOP, whatever the test left the boot watch doing.
			{
				const pbd::stop_request::boot_scope next{true};
			}
			pbd::stop_request::hand_over();
		}
		launcher_stop(const launcher_stop&) = delete;
		launcher_stop& operator=(const launcher_stop&) = delete;

		void request() const
		{
			std::ofstream(flag) << "stop\n";
		}
	};
} // namespace

// Load sees an existing stop request with no selected savestate.
PBD_TEST(PbdBootStop, LoadWithStopAlreadyRequestedLeavesNoReader)
{
	Emulator emulator;
	const launcher_stop stop;
	stop.request();
	pbd::test::check(emulator.IsStopped(true));
	const auto result = emulator.Load();
	pbd::test::check(result == game_boot_result::no_errors, "STOP during load is a clean cancellation, not a load error");
	pbd::test::check(emulator.IsStopped(true), "the cancelled load leaves nothing loading, loaded or being torn down");
	pbd::test::check(!emulator.DeserialManager(), "the cancelled load holds no savestate reader");
}

PBD_TEST(PbdBootStop, StopBeforeBootDoesNotReadTarget)
{
	Emulator emulator;
	const launcher_stop stop;
	pbd::test::check(!pbd::stop_request::requested());
	stop.request();
	pbd::test::check(pbd::stop_request::requested(), "the same boot observes STOP created after its first poll");
	pbd::test::check(emulator.IsStopped(true));
	{
		// A pending owner operation may restrict boot. An already cancelled request must touch neither it nor the target.
		const auto guard = emulator.MakeEmulationStateGuard();
		const auto result = emulator.BootGame(pbd::env::to_utf8(stop.directory.path / u8"未读.SAVESTAT.zst"), "", true);
		pbd::test::check(result == game_boot_result::no_errors, "STOP before boot is a clean cancellation, not a boot error");
	}
	pbd::test::check(emulator.BootGame(pbd::env::to_utf8(stop.directory.path / u8"未读.SAVESTAT.zst"), "", true) == game_boot_result::no_errors);
	pbd::test::check(emulator.IsStopped(true));
}

namespace
{
	using pbd::stop_request::watch_action;

	// The boot watch's look at an emulator that is running or paused, has nothing booted, or is already being torn down.
	watch_action look_at_loaded_game()
	{
		return pbd::stop_request::watch_step(false, false);
	}
	watch_action look_at_nothing_booted()
	{
		return pbd::stop_request::watch_step(true, false);
	}
	watch_action look_during_teardown()
	{
		return pbd::stop_request::watch_step(false, true);
	}
} // namespace

// Between a boot and its session no guest reader can see STOP: the boot watch answers it, and while a boot is still on the main
// thread's stack it leaves STOP to that boot's own checks. Once it took STOP the run is ending, and a session that starts in that
// teardown never reads the same STOP as well.
PBD_TEST(PbdBootStop, BootWatchAnswersStopBetweenBootAndSession)
{
	const launcher_stop stop;
	{
		const pbd::stop_request::boot_scope booting{true};
		stop.request();
		pbd::test::check(look_at_loaded_game() == watch_action::wait, "a callback reentered while boot constructs its objects never tears them down");
	}
	pbd::test::check(look_during_teardown() == watch_action::join, "a cancelled load's teardown already ends the run; the watch takes STOP for it");
	pbd::test::check(pbd::stop_request::session_path().empty(), "a session that starts during that teardown never reads the same STOP");
	pbd::test::check(!pbd::stop_request::hand_over());
	pbd::test::check(look_at_loaded_game() == watch_action::retire, "the watch has nothing left to answer");
}

// From the point where the session's own reader starts (a peer session's configuration, a held boundary, the start of play),
// STOP is that reader's alone: it ends play as it always did, as the player's stop (user_stopped) with its lobby leave, never as
// an emulation stop. The boot watch retires at once, so nothing polls for it during play.
PBD_TEST(PbdBootStop, StopAfterTheSessionTookItIsTheSessionsAlone)
{
	const launcher_stop stop;
	{
		const pbd::stop_request::boot_scope booting{true};
	}
	pbd::test::check(look_at_loaded_game() == watch_action::wait, "no STOP yet: the watch covers the run until its session starts");
	pbd::test::check(pbd::stop_request::session_path() == stop.flag, "the session's reader polls the launcher's STOP file");
	pbd::test::check(look_at_loaded_game() == watch_action::retire, "the watch retires as soon as the session holds STOP");
	stop.request();
	pbd::test::check(look_at_loaded_game() == watch_action::retire, "STOP during play is never answered with native teardown");
	pbd::test::check(pbd::stop_request::session_path() == stop.flag, "every later reader of the same session reads it");
	pbd::test::check(pbd::stop_request::requested());
}

// A match-standby game parks at its first boundary and pauses the emulator there. Its held boundary reads STOP itself, paused or
// not, and ends the hold as it always did (match_standby_cancelled, user_stopped); the boot watch must not answer it first with
// native teardown.
PBD_TEST(PbdBootStop, StopWhileTheHeldGameIsPausedIsTheHeldBoundarysToAnswer)
{
	const launcher_stop stop;
	{
		const pbd::stop_request::boot_scope booting{true};
	}
	// The held boundary's entry, before it parks the game and pauses the emulator.
	const auto held = pbd::stop_request::session_path();
	pbd::test::check(held == stop.flag);
	stop.request();
	// Paused at the boundary: neither stopped nor stopping.
	pbd::test::check(look_at_loaded_game() == watch_action::retire, "the paused held game's reader answers STOP");
	pbd::test::check(std::filesystem::exists(held), "the held boundary's next poll finds the request");
}

// A held game that returns for the next set is torn down and booted again in the same process. That boot has no session yet, so
// the watch covers it again until its session takes STOP; a boot cancelled before anything loaded quits.
PBD_TEST(PbdBootStop, EachFreshBootIsWatchedAgainUntilItsSessionTakesStop)
{
	const launcher_stop stop;
	{
		const pbd::stop_request::boot_scope booting{true};
	}
	pbd::test::check(pbd::stop_request::hand_over(), "the first game's session takes STOP");
	pbd::test::check(look_at_loaded_game() == watch_action::retire);
	{
		const pbd::stop_request::boot_scope rebooting{true};
		pbd::test::check(look_at_nothing_booted() == watch_action::wait);
	}
	pbd::test::check(look_at_loaded_game() == watch_action::wait, "the next boot is watched again");
	stop.request();
	pbd::test::check(look_at_loaded_game() == watch_action::kill, "STOP before the next session ends the returned game with native teardown");
	{
		const pbd::stop_request::boot_scope again{true};
	}
	pbd::test::check(look_at_nothing_booted() == watch_action::quit, "STOP that cancelled a boot before it loaded anything quits");
}
#endif
