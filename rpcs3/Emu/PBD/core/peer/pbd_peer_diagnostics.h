#pragma once

#include <cstdint>
#include <string>

namespace pbd::peer_diagnostics
{
	enum class rejection
	{
		none,
		tag,
		role,
		session,
		epoch,
		format,
		replay,
		source,
		version
	};
	// Fixed storage and saturating counts keep hostile traffic from growing records or wrapping counters.
	struct counters
	{
		std::uint32_t send_ok = 0, send_failed = 0, last_send_error = 0;
		std::uint32_t datagrams = 0, source_match = 0, source_mismatch = 0;
		std::uint32_t tag = 0, role = 0, session = 0, epoch = 0, format = 0, replay = 0, source = 0, version = 0;
		std::uint64_t first_datagram_us = 0;
		static void increment(std::uint32_t& count);
		void sent(bool ok, std::uint32_t error);
		void received(bool matches, std::uint64_t now);
		void rejected(rejection reason);
	};
	std::string json(const counters& c);
} // namespace pbd::peer_diagnostics
