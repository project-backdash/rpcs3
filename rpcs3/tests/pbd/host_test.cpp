#include "pbd_test.h"
#include "failing_allocations.h"
#include "Emu/PBD/platform/pbd_host_detection.h"

#include "Emu/PBD/core/util/pbd_host.h"
#include "Emu/PBD/core/session/pbd_stall_metrics.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace
{
	using pbd::host::kind;
	using pbd::host::wine_sign;
	using pbd::test::check;
} // namespace

PBD_TEST(PbdHost, OnlyWineSignsMakeAWineHost)
{
	check(pbd::host::classify({}) == std::pair{kind::other, wine_sign::none}, "A build that is not for Windows is neither");
	check(pbd::host::classify({true, false, false, {}}) == std::pair{kind::windows, wine_sign::none}, "No sign of Wine is Windows");
	check(pbd::host::classify({true, true, false, {}}) == std::pair{kind::wine, wine_sign::exported}, "The ntdll export is Wine");
	check(pbd::host::classify({true, false, true, {}}) == std::pair{kind::wine, wine_sign::install}, "A hidden export with Wine's key and tool is Wine");
	check(pbd::host::classify({true, true, false, "wine"}) == std::pair{kind::wine, wine_sign::exported}, "A real export wins over the test switch");
	check(pbd::host::classify({true, false, false, "wine"}) == std::pair{kind::wine, wine_sign::forced}, "The test switch makes Windows act as Wine");
	check(pbd::host::classify({true, false, false, "1"}) == std::pair{kind::windows, wine_sign::none}, "Only the word wine forces it");
	check(pbd::host::classify({false, true, true, "wine"}) == std::pair{kind::other, wine_sign::none}, "Nothing makes a non-Windows build Wine");
}

PBD_TEST(PbdHost, HostTextIsSafeInJsonAndReports)
{
	check(pbd::host::printable("wine-9.0 (Proton-9.0-3)") == "wine-9.0 (Proton-9.0-3)", "Ordinary version text is kept");
	check(pbd::host::printable("a\"b\\c\nd\x7f") == "abcd", "Quotes, backslashes and control bytes are dropped");
	check(pbd::host::printable("/usr/lib/wine") == " usr lib wine", "No slash survives to read as a path");
	check(pbd::host::printable(std::string(100, 'x')).size() == 64, "Text is cut at its limit");
	check(pbd::host::printable("6.1.52-valve16", 5) == "6.1.5", "A shorter limit applies");
}

PBD_TEST(PbdHost, InfoAnswerIsOneJsonLine)
{
	pbd::host::facts found;
	found.host = kind::wine;
	found.seen = wine_sign::exported;
	found.version = "9.0";
	found.build = "wine-9.0";
	found.system = "Linux";
	found.release = "6.5.0-valve";
	pbd::host::call_timings measured;
	measured.thread_times_us = 12.5;
	measured.cycle_time = true;
	measured.write_fault_us = 9.25;
	const auto text = pbd::host::info_json(found, measured);
	check(text == "{\"schema\":\"pbd-host-info-1\",\"host\":\"wine\",\"seen\":\"export\",\"wine\":\"9.0\",\"build\":\"wine-9.0\",\"system\":\"Linux\","
				  "\"release\":\"6.5.0-valve\",\"probe\":{\"thread_times_us\":12.500,\"cycle_time\":true,\"protect_us\":null,"
				  "\"write_fault_us\":9.250,\"clock_ns\":null}}",
		text);
}

#ifdef _WIN32
PBD_TEST(PbdHost, ThisProcessMatchesItsNtdll)
{
	const auto exported = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
	const auto& found = pbd::host::current();
	check(&found == &pbd::host::current(), "The host is worked out once");
	if (exported)
		check(found.host == kind::wine && found.seen == wine_sign::exported, "Under Wine the export decides");
	else
		check(found.host == kind::windows || found.seen == wine_sign::forced || found.seen == wine_sign::install, "Windows without a sign of Wine is Windows");
	check(pbd::host::wine() == (found.host == kind::wine), "wine() follows the host");
}

PBD_TEST(PbdHost, ProbeMeasuresEveryCallAndKeepsRunning)
{
	pbd::host::probe_counts counts;
	counts.thread_times = 50;
	counts.protect = 50;
	counts.faults = 20;
	counts.clock = 100;
	const auto measured = pbd::host::probe(counts);
	check(measured.thread_times_us >= 0, "GetThreadTimes is timed");
	check(measured.cycle_time, "QueryThreadCycleTime answers");
	check(measured.protect_us >= 0, "VirtualProtect is timed");
	check(measured.write_fault_us >= 0, "Every probe write faults once and continues");
	check(measured.clock_ns >= 0, "The clock is timed");
	// The handler is gone: a second probe adds its own and measures again.
	check(pbd::host::probe(counts).write_fault_us >= 0, "A second probe faults and continues too");
}

#endif

PBD_TEST(PbdHost, ForcedWineScopesCountWithoutAClock)
{
	const bool forced = pbd::host::classify({true, false, false, "wine"}).first == kind::wine;
	pbd::stall_metrics::host_counter counter(forced);
	check(counter.counted(pbd::stall_metrics::sampling::cpu), "A CPU scope returns at once");
	check(counter.counted(pbd::stall_metrics::sampling::cpu));
	check(counter.counted(pbd::stall_metrics::sampling::elapsed), "An elapsed scope returns at once");
	check(counter.counted_point(), "A point returns at once");
	const auto counts = counter.read();
	check(counts.scopes == 3 && counts.cpu_scopes == 2 && counts.points == 1, "Scopes, CPU scopes and points are counted apart");

	pbd::stall_metrics::host_counter windows(false);
	check(!windows.counted(pbd::stall_metrics::sampling::cpu) && !windows.counted_point(), "On Windows every scope is measured");
	const auto none = windows.read();
	check(none.scopes == 0 && none.cpu_scopes == 0 && none.points == 0, "On Windows nothing is counted");
}

PBD_TEST(PbdHostMetrics, CounterAndFrequencyUseTheSameNativeClock)
{
	// Bracket the sample with independent host readings. A slow scheduler can widen the interval without failing it.
#ifdef _WIN32
	LARGE_INTEGER before{}, after{}, frequency{};
	check(QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0);
	check(QueryPerformanceCounter(&before));
	const auto sample = pbd::host::metrics::counter();
	check(QueryPerformanceCounter(&after));
	check(sample >= static_cast<std::uint64_t>(before.QuadPart) && sample <= static_cast<std::uint64_t>(after.QuadPart));
	check(pbd::host::metrics::frequency() == static_cast<std::uint64_t>(frequency.QuadPart));
#else
	using clock = std::chrono::steady_clock;
	const auto before = clock::now();
	const clock::time_point sample{clock::duration{static_cast<clock::rep>(pbd::host::metrics::counter())}};
	check(before <= sample && sample <= clock::now());
	check(pbd::host::metrics::frequency() == static_cast<std::uint64_t>(std::chrono::duration_cast<clock::duration>(std::chrono::seconds(1)).count()));
#endif
}

PBD_TEST(PbdHost, WineRecognitionSurvivesMissingVersionStorage)
{
	const std::string build(128, 'x');
	const auto result = pbd::host::detect_host({true, true, false, {}}, [&](pbd::host::facts& host)
	{
		const pbd::test::failing_allocations fail;
		host.build = pbd::host::printable(build);
	});
	check(result.host == kind::wine && result.seen == wine_sign::exported && result.build.empty());
}
