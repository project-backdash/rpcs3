#include "pbd_test.h"

#include "Emu/PBD/core/util/pbd_host_timing.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace
{
	using pbd::test::check;

	// The number after "\"name\":" in a row, or a negative value when the field is missing.
	double field(const std::string& row, std::string_view name)
	{
		const auto key = "\"" + std::string(name) + "\":";
		const auto at = row.find(key);
		return at == std::string::npos ? -1 : std::strtod(row.c_str() + at + key.size(), nullptr);
	}

	bool has(const std::string& text, std::string_view part)
	{
		return text.find(part) != std::string::npos;
	}

	constexpr std::uint64_t ms(double value)
	{
		return static_cast<std::uint64_t>(value * 1e6);
	}
} // namespace

PBD_TEST(PbdHostTiming, ARowIsWrittenEvery600LiveTicks)
{
	pbd::host_timing::recorder stretch;
	pbd::host_timing::totals now;
	std::uint64_t at = ms(1000);
	check(!stretch.live(at, now), "The first live tick only starts the stretch");
	check(!stretch.pending());
	for (std::uint32_t tick = 1; tick < pbd::host_timing::row_ticks; tick++)
	{
		at += ms(16.68);
		now.faults += 160;
		now.cpu_scopes += 100;
		now.scopes += 150;
		check(!stretch.live(at, now), "No row before 600 live ticks");
	}
	at += ms(16.68);
	now.replayed_ticks = 30;
	now.corrections = 6;
	now.hold_ns = ms(2.5);
	check(stretch.live(at, now), "The 600th live tick asks for a row");
	std::string row;
	stretch.row(row, 1234, false, at, now, {"9.0", "Linux", "6.5.0", "export"});
	check(row.starts_with("{\"type\":\"host_timing\",") && row.ends_with("}\n"), row);
	check(field(row, "through") == 1234 && field(row, "live_ticks") == 600, row);
	check(field(row, "live_ticks_per_s") > 59.9 && field(row, "live_ticks_per_s") < 60.0, row);
	check(field(row, "live_tick_ms_p50") == 17.0 && field(row, "live_tick_ms_p95") == 17.0, row);
	check(field(row, "wall_ms") > 10007 && field(row, "wall_ms") < 10009, row);
	check(field(row, "replayed_ticks") == 30 && field(row, "corrections") == 6 && field(row, "hold_ms") == 2.5, row);
	check(field(row, "faults") == 599 * 160 && field(row, "cpu_scopes") == 599 * 100 && field(row, "scopes") == 599 * 150, row);
	check(has(row, "\"end\":false") && has(row, "\"wine\":\"9.0\",\"system\":\"Linux\",\"release\":\"6.5.0\",\"seen\":\"export\""), row);
	check(!stretch.pending(), "A row starts the next stretch");
}

PBD_TEST(PbdHostTiming, SlowTicksShowInP95AndRowsReportGrowthOnly)
{
	pbd::host_timing::recorder stretch;
	pbd::host_timing::totals now{100, 10, 0, 5000};
	std::uint64_t at = 0;
	stretch.live(at, now);
	for (std::uint32_t tick = 1; tick <= 100; tick++)
	{
		at += tick % 10 == 0 ? ms(33.4) : ms(16.6);
		stretch.live(at, now);
	}
	now.replayed_ticks += 12;
	now.faults += 800;
	std::string row;
	stretch.row(row, 101, true, at + ms(5), now, {"", "", "", "forced"});
	check(field(row, "live_ticks") == 100 && field(row, "replayed_ticks") == 12 && field(row, "faults") == 800, row);
	check(field(row, "live_tick_ms_p50") == 17.0, row);
	check(field(row, "live_tick_ms_p95") == 33.5, "One tick in ten at 33 ms is the 95th percentile");
	check(has(row, "\"end\":true") && has(row, "\"seen\":\"forced\""), row);

	at += ms(16.6);
	stretch.live(at, now);
	std::string next;
	stretch.row(next, 102, true, at, now, {"", "", "", "forced"});
	check(field(next, "replayed_ticks") == 0 && field(next, "faults") == 0, "The next row counts from the previous one");
}

PBD_TEST(PbdHostTiming, VeryLongTicksLandInTheLastBin)
{
	std::array<std::uint32_t, pbd::host_timing::bins> histogram{};
	histogram[pbd::host_timing::bins - 1] = 1;
	check(pbd::host_timing::percentile_ms(histogram, 1, 0.95) == 100.0, "A tick of 100 ms or more reads as 100");
	check(pbd::host_timing::percentile_ms(histogram, 0, 0.95) == 0, "No ticks read as zero");
}
