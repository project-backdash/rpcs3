#include "Emu/PBD/core/util/pbd_host.h"

namespace pbd::host
{
	std::string printable(std::string_view text, std::size_t limit)
	{
		std::string out;
		for (const char c : text)
		{
			if (out.size() == limit)
				break;
			if (c == '/')
				out += ' ';
			else if (c >= 0x20 && c <= 0x7e && c != '"' && c != '\\')
				out += c;
		}
		return out;
	}

	std::string info_json(const facts& found, const call_timings& measured)
	{
		json::object_writer probe;
		const auto timing = [&probe](std::string_view field, double value, int digits)
		{
			if (value < 0)
				probe.null(field);
			else
				probe.fixed(field, value, digits);
		};
		timing("thread_times_us", measured.thread_times_us, 3);
		probe.boolean("cycle_time", measured.cycle_time);
		timing("protect_us", measured.protect_us, 3);
		timing("write_fault_us", measured.write_fault_us, 3);
		timing("clock_ns", measured.clock_ns, 1);
		return json::object_writer{}
		    .string("schema", "pbd-host-info-1")
		    .string("host", name(found.host))
		    .string("seen", name(found.seen))
		    .string("wine", found.version)
		    .string("build", found.build)
		    .string("system", found.system)
		    .string("release", found.release)
		    .value("probe", probe.text())
		    .text();
	}
} // namespace pbd::host
