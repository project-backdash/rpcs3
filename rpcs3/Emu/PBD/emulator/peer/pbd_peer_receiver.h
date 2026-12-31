#pragma once

// The receive thread of a peer session: it stamps each datagram on arrival, checks it against the match's key, queues it for
// the game, and notices when the other PC ends the session or falls silent.

#include "Emu/PBD/emulator/peer/pbd_peer_match.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <filesystem>
#include <optional>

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
		// The receiver keeps the first accepted end until the host's stop record exists.
		std::optional<pbd::peer_message::end_message> pending_end{};
		u64 end_heard_us = 0, retry_us = 0;
		bool wait_failure_logged = false;
		pbd::peer_message::receive_clock direct_clock{}, relay_clock{};

		void run();
		void poll_once(u64 now_us);
		void reset_watch(u64 epoch) noexcept;
		// Tells the other PC that this one is still there while its game sends nothing in a fight. Without it a game that
		// stands still looks like a lost connection.
		void answer_for_a_still_game(u64 now_us);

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
		// Before the other PC takes the silence for a lost connection (path_quiet_us), and longer than a slow frame.
		static constexpr u64 still_after_us = 300'000;
		// Often enough that a few lost answers leave no silence that long.
		static constexpr u64 answer_every_us = 100'000;
		static_assert(still_after_us + pbd::socket::wait_ms * 1'000 < pbd::peer_endpoint::path_quiet_us);

		// Under the receive lock. A deque that cannot grow loses only the incoming datagram,
		// exactly as at the queue limit. Authentication and end notices precede this step.
		template <typename Push>
		static void enqueue(peer_state::rx_state& incoming, Push push) noexcept
		{
			if (incoming.queue.size() >= queued_datagrams || !pbd::try_optional(push))
				incoming.overflow.fetch_add(1, std::memory_order_relaxed);
		}

		// True if a batch limit or transient socket error left the queue undrained.
		bool receive_available(pbd::socket::handle receiving);
		const char* timeout_at(u64 now_us);
		void peer_notice(u64 now_us, const pbd::peer_message::end_message* end = nullptr, const char* timeout = nullptr);
	};
} // namespace pbd::session_runtime
