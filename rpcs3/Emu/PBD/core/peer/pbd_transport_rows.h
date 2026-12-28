#pragma once

#include "Emu/PBD/core/util/pbd_json.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// The rows of peer-transport.jsonl that the launcher reads for its connection report, its match history and the pace of a
// Ranked game. It finds some of them by how the line starts, so the type is the first field.
namespace pbd::transport_rows
{
	using u32 = std::uint32_t;
	using s32 = std::int32_t;
	using u64 = std::uint64_t;

	inline std::string round_trip(u32 boundary, u64 rtt_us)
	{
		return json::object_writer{}
		    .string("type", "rtt")
		    .integer("boundary", boundary)
		    .integer("rtt_us", rtt_us)
		    .line();
	}

	// This PC's lead over the other one, in thousandths of a tick, and what the pacing makes of it.
	struct lead
	{
		s32 milliticks, smoothed_milliticks, remote_milliticks, error_milliticks;
		s32 slew_pending_us, slewed_us;
		u32 one_way_us;
	};

	inline std::string advantage(u32 boundary, const lead& now)
	{
		return json::object_writer{}
		    .string("type", "advantage")
		    .integer("boundary", boundary)
		    .integer("milliticks", now.milliticks)
		    .integer("smoothed_milliticks", now.smoothed_milliticks)
		    .integer("remote_milliticks", now.remote_milliticks)
		    .integer("error_milliticks", now.error_milliticks)
		    .integer("slew_pending_us", now.slew_pending_us)
		    .integer("slewed_us", now.slewed_us)
		    .integer("one_way_us", now.one_way_us)
		    .line();
	}

	// A boundary that waited for the other PC's input. `ahead` is how many ticks it would have predicted.
	inline std::string hold(u32 boundary, bool lockstep, u64 waited_ns, u32 ahead)
	{
		return json::object_writer{}
		    .string("type", "hold")
		    .integer("boundary", boundary)
		    .boolean("lockstep", lockstep)
		    .integer("ns", waited_ns)
		    .integer("ahead0", ahead)
		    .line();
	}

	std::string delay_decided(u32 boundary, u32 smallest_rtt_us, u32 median_rtt_us, u32 samples, u32 delay);

	// The delay a session opens with. Per seat the line also names the other seat's, for the set's connection report.
	inline std::string delay_applied(u32 boundary, u32 delay, std::optional<u32> opponent)
	{
		json::object_writer row;
		row.string("type", "input_delay_applied").integer("boundary", boundary).integer("input_delay", delay);
		if (opponent)
			row.integer("opponent_delay", *opponent);
		return row.line();
	}

	// A change that lands at a round call.
	inline std::string round_delay(u32 boundary, u32 role, u32 delay)
	{
		return json::object_writer{}
		    .string("type", "round_delay_applied")
		    .integer("boundary", boundary)
		    .integer("role", role)
		    .integer("input_delay", delay)
		    .line();
	}

	// One frame of a change during a fight.
	inline std::string delay_step(u32 boundary, u32 role, u32 from, u32 to, bool lockstep)
	{
		return json::object_writer{}
		    .string("type", "input_delay_step")
		    .integer("boundary", boundary)
		    .integer("role", role)
		    .integer("from", from)
		    .integer("to", to)
		    .boolean("lockstep", lockstep)
		    .line();
	}

	// A segment's state digest. The one of segment 0 is the PC's setup and names its processor.
	std::string segment_digest(u32 segment, u32 boundary, u32 digest, u32 session, u32 role, std::string_view cpu_model);
} // namespace pbd::transport_rows
