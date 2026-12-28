#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// host_timing rows of tick-correction.jsonl, written only under Wine, so a Proton problem report shows whether the game
// kept 60 ticks a second.
namespace pbd::host_timing
{
	inline constexpr std::uint32_t row_ticks = 600;
	inline constexpr std::size_t bins = 200;

	// The session's cumulative counters at one moment. A row reports how much each grew since the previous row.
	struct totals
	{
		std::uint64_t replayed_ticks = 0, corrections = 0, hold_ns = 0, faults = 0, fault_handler_ns = 0, arm_calls = 0,
					  arm_ns = 0, ring_ns = 0, scopes = 0, cpu_scopes = 0, points = 0;
	};

	// The host facts every row repeats, because a report carries only the end of launcher.log. pbd::host::printable() has
	// taken out what JSON would need escaped.
	struct host_text
	{
		std::string_view wine, system, release, seen;
	};

	// The time below which `fraction` of the counted ticks fell: the upper edge of that bin, in ms.
	double percentile_ms(const std::array<std::uint32_t, bins>& histogram, std::uint64_t count, double fraction) noexcept;

	class recorder
	{
		std::array<std::uint32_t, bins> histogram{};
		std::uint64_t ticks = 0, begin_ns = 0, last_ns = 0;
		totals before{};
		bool started = false;

	public:
		// A live tick completed at `now_ns`, with the session's counters `now`. The first one only starts the stretch. True when
		// a row is due.
		bool live(std::uint64_t now_ns, const totals& now) noexcept;

		bool pending() const noexcept
		{
			return ticks != 0;
		}

		// Replaces `text` with the row for the stretch up to `now_ns`, through boundary `through`; the next stretch starts
		// here. The caller's string is reused, so a row allocates nothing once the string has held one.
		void row(std::string& text, std::uint32_t through, bool end, std::uint64_t now_ns, const totals& now, const host_text& host);
	};

	// The session's side, kept by the boundary owner. Off unless the emulator runs under Wine.
	struct state
	{
		bool enabled = false, ended = false, failure_logged = false;
		std::uint64_t replayed_ticks = 0, ring_ns = 0;
		recorder stretch;
	};
} // namespace pbd::host_timing
