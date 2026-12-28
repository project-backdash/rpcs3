#include "Emu/PBD/core/peer/pbd_transport_rows.h"

namespace pbd::transport_rows
{
	std::string delay_decided(u32 boundary, u32 smallest_rtt_us, u32 median_rtt_us, u32 samples, u32 delay)
	{
		return json::object_writer{}
		    .string("type", "input_delay_decided")
		    .integer("boundary", boundary)
		    .integer("rtt_smallest_us", smallest_rtt_us)
		    .integer("rtt_median_us", median_rtt_us)
		    .integer("samples", samples)
		    .integer("input_delay", delay)
		    .line();
	}

	std::string segment_digest(u32 segment, u32 boundary, u32 digest, u32 session, u32 role, std::string_view cpu_model)
	{
		json::object_writer row;
		row.string("type", "session_segment_digest")
			.integer("segment", segment)
			.integer("boundary", boundary)
			.integer("digest", digest)
			.integer("session", session)
			.integer("role", role);
		if (segment == 0)
			row.string("cpu_model", cpu_model);
		return row.line();
	}
} // namespace pbd::transport_rows
