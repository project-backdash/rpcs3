#pragma once

#include <cstdint>

// Whether the end of a session is this player giving up the seat.
namespace pbd::lobby_set
{
	// Keep the original leave decision. Preparation may throw before the channel takes the row. Once it has a
	// serial, only the writer can finish it. Never offer a second leave, even if reporting the first threw.
	template <typename Channel, typename Publish>
	bool publish_leave(const Channel& channel, Publish publish) noexcept
	{
		const auto before = channel.last_event();
		for (unsigned attempt = 0; attempt < 2; ++attempt)
		{
			try
			{
				return publish();
			}
			catch (...)
			{
				if (channel.last_event() != before)
					return true;
			}
		}
		return false;
	}

	// A deliberate quit gives up the seat only if no earlier end or lost peer forced it.
	// Use the clock and peer status at that first request; publish after the channel's owner has drained.
	inline constexpr std::uint64_t leave_peer_silence_us = 1000000;
	struct end_facts
	{
		bool user_stop = false, window_close = false, still_collecting = false;
		bool peer_watched = false, peer_ended = false;
		// The other PC's last valid datagram and the time of this end, in microseconds of the same clock.
		std::uint64_t peer_heard_us = 0, now_us = 0;
	};
	inline bool peer_still_sending(const end_facts& facts)
	{
		if (!facts.peer_watched)
			return true;
		return !facts.peer_ended && facts.peer_heard_us &&
		       (facts.peer_heard_us >= facts.now_us || facts.now_us - facts.peer_heard_us < leave_peer_silence_us);
	}
	inline bool leave_on_end(const end_facts& facts)
	{
		return (facts.user_stop || facts.window_close) && facts.still_collecting && peer_still_sending(facts);
	}
} // namespace pbd::lobby_set
