#pragma once

// The receive thread of a peer session: it stamps each datagram on arrival, checks it against the match's key, queues it for
// the game, and notices when the other PC ends the session or falls silent.

#include "Emu/PBD/emulator/peer/pbd_peer_match.h"

#include <filesystem>

namespace pbd::session_runtime
{
	struct peer_receiver
	{
		peer_state::link_state& link;
		peer_state::rx_state& rx;
		const u32 role, session; // of this match, set before the thread starts
		const std::filesystem::path& directory;
		const pbd::socket::handle sock;
		const bool watch_peer;
		u64 key_epoch = 0;
		u64 target_heard_us = 0; // when the send target itself was last heard under the watched key
		bool peer_notice_written = false;
		bool wait_failure_logged = false;

		void run();

		// Only this thread writes the time, so it needs no order with other memory.
		u64 watched() const noexcept
		{
			return link.watched_valid_us.load(std::memory_order_relaxed);
		}

		// At most this many datagrams before run() checks its watches and the other socket again. Anyone can send to the open
		// port, and traffic that never lets up must not keep a lost opponent from being noticed.
		static constexpr u32 datagrams_per_pass = 256;
		// More than a game thread that stops for a while leaves unread; the rest is dropped and counted.
		static constexpr usz queued_datagrams = 8192;

		void receive_available(pbd::socket::handle receiving);
		void peer_notice(const char* reason, u32 remote_reason, u32 remote_tick);
	};
} // namespace pbd::session_runtime
