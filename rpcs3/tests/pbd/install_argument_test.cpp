#include "pbd_test.h"
#include "test_switches.h"
#include "util/pbd_boot_pause.h"
#include "util/pbd_install_argument.h"

#include <array>
#include <functional>
#include <string_view>
#include <type_traits>

PBD_TEST(PbdInstallArgument, PreservesUnicodeAndExistingOptionForms)
{
	using namespace std::literals;
	using pbd::test::check;
	const std::array args{L"rpcs3.exe"sv, L"--headless"sv, L"--installfw"sv, L"D:\\تجربة中文\\PS3UPDAT.PUP"sv};
	check(pbd::install_argument(args, L"--installfw") == args[3], "preserve the Windows firmware path");
	const std::array missing{L"rpcs3.exe"sv, L"--installpkg"sv, L"--"sv, L"--installpkg=ignored"sv};
	check(!pbd::install_argument(missing, L"--installpkg"));
	const std::array pkg{L"rpcs3.exe"sv, L"--installpkg=first.pkg"sv, L"--installpkg"sv, L"D:\\中文\\game.pkg"sv, L"--"sv, L"--installpkg=ignored"sv};
	check(pbd::install_argument(pkg, L"--installpkg") == pkg[3], "last parsed package value wins");
	check(!pbd::install_argument(args, L"--installpkg"), "unselected option remains absent");
}

PBD_TEST(PbdInstallArgument, RestoresSurvivingConfigAndBootArgumentPositions)
{
	using namespace std::literals;
	using pbd::test::check;
	// The strings here model Qt/CRT's lossy arguments. Restoration uses these indices in GetCommandLineW.
	const std::array original{L"rpcs3.exe"sv, L"-platform"sv, L"windows"sv, L"--no-gui"sv,
		L"--config"sv, L"D:\\???????\\config.yml"sv, L"--input-config"sv, L"capture-123"sv, L"D:\\???????\\EBOOT.BIN"sv};
	const std::array retained{original[0], original[3], original[4], original[5], original[6], original[7], original[8]};
	const auto indices = pbd::retained_argument_indices<std::wstring_view>(original, retained);
	check(indices.has_value(), "the surviving Qt arguments map to their original positions");
	check(*indices == std::vector<std::size_t>{0, 3, 4, 5, 6, 7, 8}, "config and positional boot paths use wide originals");
	const std::array unknown{L"rpcs3.exe"sv, L"new Qt argument"sv};
	check(!pbd::retained_argument_indices<std::wstring_view>(original, unknown), "unknown Qt rewriting preserves fallback");
	const std::array repeated{L"same"sv, L"same"sv};
	check(*pbd::retained_argument_indices<std::wstring_view>(repeated, repeated) == std::vector<std::size_t>{0, 1}, "duplicates stay ordered");
}

PBD_TEST(PbdInstallArgument, ATargetAfterTheSeparatorRetainsItsUnicodePath)
{
	using namespace std::literals;
	const std::array args{L"rpcs3.exe"sv, L"--no-gui"sv, L"--"sv, L"D:\\中文\\game.elf"sv, L"guest"sv};
	pbd::test::check(pbd::barrier_path(args) == args[3]);
	pbd::test::check(!pbd::barrier_path(std::span(args).first(3)));
}

PBD_TEST(PbdInstallArgument, ACancelledBootResumesOnlyTheGameThePickerPaused)
{
	struct game
	{
		int generation = 1;
		bool running = true;
		int GetEmulationIdentifier() const
		{
			return generation;
		}
		bool IsRunning() const
		{
			return running;
		}
		bool IsPaused() const
		{
			return !running;
		}
		bool Pause()
		{
			running = false;
			return true;
		}
		void Resume()
		{
			running = true;
		}
	} emu;
	pbd::test::test_switches switches;
	switches.set("PBD_SESSION", "1");
	pbd::test::check(!pbd::desktop_pause(emu) && emu.running);
	{
		const pbd::picker_pause pause(emu);
		static_assert(!std::is_copy_constructible_v<decltype(pause)>);
		pbd::test::check(emu.running);
	}
	switches.set("PBD_SESSION", "0");
	{
		const pbd::picker_pause pause(emu);
	}
	pbd::test::check(emu.running);
	emu.running = false;
	{
		const pbd::picker_pause pause(emu);
	}
	pbd::test::check(!emu.running);
	emu.running = true;
	{
		const pbd::picker_pause pause(emu);
		++emu.generation;
	}
	pbd::test::check(!emu.running);
}

PBD_TEST(PbdInstallArgument, OnlyTheStoppingGameMayResumeAtExit)
{
	struct game
	{
		enum class stop_counter_t
		{
			first,
			next
		};
		stop_counter_t current = stop_counter_t::first;
		unsigned resumes = 0;
		void Resume()
		{
			++resumes;
		}
		void CallFromMainThread(std::function<void()> call, stop_counter_t generation)
		{
			if (generation == current)
				call();
		}
	} emu;

	const auto stopping = emu.current;
	pbd::resume_for_exit(emu, stopping);
	pbd::test::check(emu.resumes == 1);
	emu.current = game::stop_counter_t::next;
	pbd::resume_for_exit(emu, stopping);
	pbd::test::check(emu.resumes == 1);
}
