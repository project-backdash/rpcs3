#include "pbd_test.h"
#include "Utilities/pbd_owned_process.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string_view>

#ifdef _WIN32
#include <shellapi.h>

static constexpr wchar_t idle_child_arguments[] = L" --gtest_also_run_disabled_tests --gtest_filter=PbdOwnedProcess.DISABLED_IdleChild --pbd-owned-child";

// These two entry points are selected explicitly by the subprocesses below. A normal run only counts
// the tests which inspect the lifetime of a process.
PBD_TEST(PbdOwnedProcess, DISABLED_IdleChild)
{
	if (std::wstring_view(GetCommandLineW()).find(L"--pbd-owned-child") == std::wstring_view::npos)
		return;
	Sleep(INFINITE);
}

PBD_TEST(PbdOwnedProcess, DISABLED_HoldingOwner)
{
	int count = 0;
	auto arguments = CommandLineToArgvW(GetCommandLineW(), &count);
	std::filesystem::path file;
	for (int index = 0; arguments && index < count; ++index)
	{
		const std::wstring_view argument(arguments[index]);
		constexpr std::wstring_view prefix = L"--pbd-owner-file=";
		if (argument.starts_with(prefix))
			file = argument.substr(prefix.size());
	}
	LocalFree(arguments);
	if (file.empty())
		return;
	wchar_t executable[32768]{};
	pbd::test::check(GetModuleFileNameW(nullptr, executable, 32768));
	pbd::process::owned_child reporter;
	pbd::test::check(reporter.start(executable, pbd::process::quote_argument(executable) + idle_child_arguments));
	std::ofstream(file) << GetProcessId(reporter.handle());
	Sleep(INFINITE);
}

PBD_TEST(PbdOwnedProcess, KillingOwnerAlsoEndsItsReporterWithoutRunningDestructors)
{
	const auto directory = std::filesystem::temp_directory_path() /
	                       ("pbd-owned-process-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directory(directory);
	struct cleanup
	{
		std::filesystem::path directory;
		HANDLE owner = nullptr, reporter = nullptr;
		~cleanup()
		{
			for (const auto process : {owner, reporter})
				if (process)
				{
					TerminateProcess(process, 1);
					WaitForSingleObject(process, 5000);
					CloseHandle(process);
				}
			std::filesystem::remove_all(directory);
		}
	} reap{directory};
	const auto file = directory / L"reporter-中文.pid";
	wchar_t executable[32768]{};
	pbd::test::check(GetModuleFileNameW(nullptr, executable, 32768));
	auto command = pbd::process::quote_argument(executable) + L" --gtest_also_run_disabled_tests --gtest_filter=PbdOwnedProcess.DISABLED_HoldingOwner " +
	               pbd::process::quote_argument(L"--pbd-owner-file=" + file.wstring());
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION owner{};
	pbd::test::check(CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
		nullptr, nullptr, &startup, &owner));
	reap.owner = owner.hProcess;
	CloseHandle(owner.hThread);
	DWORD reporter_pid = 0;
	for (int poll = 0; poll < 100 && !reporter_pid; ++poll)
	{
		std::ifstream(file) >> reporter_pid;
		if (!reporter_pid)
			Sleep(50);
	}
	pbd::test::check(reporter_pid != 0, "the owner must start its error reporter before it is killed");
	reap.reporter = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, reporter_pid);
	pbd::test::check(reap.reporter);
	pbd::test::check(TerminateProcess(reap.owner, 1));
	pbd::test::check(WaitForSingleObject(reap.owner, 5000) == WAIT_OBJECT_0);
	pbd::test::check(WaitForSingleObject(reap.reporter, 5000) == WAIT_OBJECT_0,
		"killing a crashed game must also end the error reporter it started");
}

PBD_TEST(PbdOwnedProcess, ErrorReporterEndsWhenItsOwnerDisappears)
{
	wchar_t executable[32768]{};
	pbd::test::check(GetModuleFileNameW(nullptr, executable, 32768));
	HANDLE observer = nullptr;
	{
		pbd::process::owned_child child;
		pbd::test::check(!child.start(L"", L""));
		pbd::test::check(!child.handle(), "failed creation must not publish a reporter process");
		pbd::test::check(child.start(executable, pbd::process::quote_argument(executable) + idle_child_arguments));
		const HANDLE original = child.handle();
		pbd::test::check(!child.start(executable, pbd::process::quote_argument(executable)),
			"an active reporter cannot be replaced by another process");
		pbd::test::check(child.handle() == original);
		pbd::test::check(DuplicateHandle(GetCurrentProcess(), child.handle(), GetCurrentProcess(),
			&observer, SYNCHRONIZE | PROCESS_TERMINATE, FALSE, 0));
		pbd::test::check(WaitForSingleObject(observer, 100) == WAIT_TIMEOUT);
	}
	const auto ended = WaitForSingleObject(observer, 5000);
	if (ended != WAIT_OBJECT_0)
	{
		// Reap this test's worker even when the lifetime assertion fails.
		TerminateProcess(observer, 1);
		WaitForSingleObject(observer, 5000);
	}
	CloseHandle(observer);
	pbd::test::check(ended == WAIT_OBJECT_0, "an error reporter must not outlive the process that owns it");
}

PBD_TEST(PbdOwnedProcess, QuotesUnicodeSpacesAndLiteralQuotes)
{
	using pbd::test::check;
	check(pbd::process::quote_argument(L"") == L"\"\"");
	check(pbd::process::quote_argument(L"C:\\a b\\中文.exe") == L"\"C:\\a b\\中文.exe\"");
	check(pbd::process::quote_argument(LR"(text "quoted" \)") == LR"q("text \"quoted\" \\")q");
}
#endif
