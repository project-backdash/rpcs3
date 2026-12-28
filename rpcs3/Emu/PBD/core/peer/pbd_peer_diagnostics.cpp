#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"

#include "Emu/PBD/core/util/pbd_json.h"

#include <limits>

namespace pbd::peer_diagnostics
{
	void counters::increment(std::uint32_t& count)
	{
		if (count != std::numeric_limits<std::uint32_t>::max())
			++count;
	}

	void counters::sent(bool ok, std::uint32_t error)
	{
		increment(ok ? send_ok : send_failed);
		if (!ok)
			last_send_error = error;
	}

	void counters::received(bool matches, std::uint64_t now)
	{
		increment(datagrams);
		increment(matches ? source_match : source_mismatch);
		if (!first_datagram_us)
			first_datagram_us = now;
	}

	void counters::rejected(rejection reason)
	{
		switch (reason)
		{
		case rejection::tag: increment(tag); break;
		case rejection::role: increment(role); break;
		case rejection::session: increment(session); break;
		case rejection::epoch: increment(epoch); break;
		case rejection::format: increment(format); break;
		case rejection::replay: increment(replay); break;
		case rejection::source: increment(source); break;
		case rejection::version: increment(version); break;
		case rejection::none: break;
		}
	}

	std::string json(const counters& c)
	{
		return pbd::json::object_writer{}
		    .integer("sendOk", c.send_ok)
		    .integer("sendFailed", c.send_failed)
		    .integer("lastSendError", c.last_send_error)
		    .integer("datagrams", c.datagrams)
		    .integer("sourceMatch", c.source_match)
		    .integer("sourceMismatch", c.source_mismatch)
		    .integer("firstDatagramUs", c.first_datagram_us)
		    .integer("rejectTag", c.tag)
		    .integer("rejectRole", c.role)
		    .integer("rejectSession", c.session)
		    .integer("rejectEpoch", c.epoch)
		    .integer("rejectFormat", c.format)
		    .integer("rejectReplay", c.replay)
		    .integer("rejectSource", c.source)
		    .integer("rejectVersion", c.version)
		    .text();
	}
} // namespace pbd::peer_diagnostics
