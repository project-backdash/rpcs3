#include "Emu/PBD/core/util/pbd_host_timing.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pbd::host_timing
{
	namespace
	{
		// Live tick times are kept in 0.5 ms bins; the last bin also holds every tick of 100 ms or more.
		constexpr std::uint64_t bin_ns = 500'000;
	} // namespace

	double percentile_ms(const std::array<std::uint32_t, bins>& histogram, std::uint64_t count, double fraction) noexcept
	{
		if (!count)
			return 0;
		const auto wanted = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::ceil(fraction * static_cast<double>(count))));
		std::uint64_t seen = 0;
		for (std::size_t bin = 0; bin < bins; bin++)
		{
			seen += histogram[bin];
			if (seen >= wanted)
				return static_cast<double>((bin + 1) * bin_ns) / 1e6;
		}
		return static_cast<double>(bins * bin_ns) / 1e6;
	}

	bool recorder::live(std::uint64_t now_ns, const totals& now) noexcept
	{
		if (!started)
		{
			started = true;
			begin_ns = last_ns = now_ns;
			before = now;
			return false;
		}
		histogram[std::min<std::uint64_t>((now_ns - last_ns) / bin_ns, bins - 1)]++;
		last_ns = now_ns;
		return ++ticks >= row_ticks;
	}

	void recorder::row(std::string& text, std::uint32_t through, bool end, std::uint64_t now_ns, const totals& now, const host_text& host)
	{
		const auto grew = [](std::uint64_t later, std::uint64_t earlier)
		{
			return static_cast<unsigned long long>(later >= earlier ? later - earlier : 0);
		};
		const double wall_ms = static_cast<double>(now_ns - begin_ns) / 1e6;
		char numbers[640];
		std::snprintf(numbers, sizeof(numbers),
			"{\"type\":\"host_timing\",\"through\":%u,\"end\":%s,\"live_ticks\":%llu,\"replayed_ticks\":%llu,\"corrections\":%llu,"
			"\"wall_ms\":%.1f,\"live_ticks_per_s\":%.2f,\"live_tick_ms_p50\":%.1f,\"live_tick_ms_p95\":%.1f,\"hold_ms\":%.1f,"
			"\"faults\":%llu,\"fault_handler_ns\":%llu,\"arm_calls\":%llu,\"arm_ns\":%llu,\"ring_ns\":%llu,"
			"\"scopes\":%llu,\"cpu_scopes\":%llu,\"points\":%llu,",
			through, end ? "true" : "false", static_cast<unsigned long long>(ticks), grew(now.replayed_ticks, before.replayed_ticks),
			grew(now.corrections, before.corrections), wall_ms, wall_ms > 0 ? static_cast<double>(ticks) * 1000.0 / wall_ms : 0.0,
			percentile_ms(histogram, ticks, 0.5), percentile_ms(histogram, ticks, 0.95),
			static_cast<double>(grew(now.hold_ns, before.hold_ns)) / 1e6, grew(now.faults, before.faults),
			grew(now.fault_handler_ns, before.fault_handler_ns), grew(now.arm_calls, before.arm_calls), grew(now.arm_ns, before.arm_ns),
			grew(now.ring_ns, before.ring_ns), grew(now.scopes, before.scopes), grew(now.cpu_scopes, before.cpu_scopes),
			grew(now.points, before.points));
		text = numbers;
		text += "\"wine\":\"";
		text += host.wine;
		text += "\",\"system\":\"";
		text += host.system;
		text += "\",\"release\":\"";
		text += host.release;
		text += "\",\"seen\":\"";
		text += host.seen;
		text += "\"}\n";
		histogram.fill(0);
		ticks = 0;
		begin_ns = now_ns;
		before = now;
	}
} // namespace pbd::host_timing
