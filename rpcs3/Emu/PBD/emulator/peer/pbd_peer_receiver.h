#pragma once

namespace pbd::session_runtime
{
	struct peer_receiver
	{
		session_runtime::peer_state& peer;
		const std::filesystem::path& directory;
		const pbd::socket::handle sock;
		const bool watch_peer;
		u64 last_valid_us = 0;
		u64 key_epoch = 0;
		bool peer_notice_written = false;

		void run()
		{
			while (!peer.rx.stop.load(std::memory_order_acquire))
			{
				const u64 now_us = std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count();
				const auto active_epoch = peer.link.auth.epoch();
				if (active_epoch != key_epoch || peer.link.auth.retired() || peer.link.terminal_idle.load(std::memory_order_acquire))
				{
					last_valid_us = 0; // A completed authenticated set is quiescent until its fresh next key arrives.
					peer.link.watched_valid_us.store(0, std::memory_order_release);
				}
				key_epoch = active_epoch;
				peer.link.recovery.poll(now_us, peer.link.auth.retired() || peer.link.terminal_idle.load(std::memory_order_acquire));
				const auto recovery = peer.link.recovery.traffic();
				const bool protected_match = recovery.enabled && peer.link.auth.current(recovery.epoch);
				pbd::session_wait::recovering().store(protected_match && recovery.recovering, std::memory_order_release);
				if (protected_match && peer.link.recovery.expired(now_us))
					peer_notice("peer_recovery_timeout", ~0u, ~0u);
				if (watch_peer && !protected_match && last_valid_us && now_us - last_valid_us >= pbd::session_health::peer_silence_us)
					peer_notice("peer_silence_timeout", ~0u, ~0u);

				const auto ready = pbd::socket::readable(sock, peer.link.relay_socket.handle());
				if (ready.direct)
					receive_available(sock);
				if (ready.local)
					receive_available(peer.link.relay_socket.handle());
			}
			pbd::session_wait::recovering().store(false, std::memory_order_release);
		}

		// At most this many datagrams before run() checks its watches and the other socket again. Anyone can send to the open
		// port, and traffic that never lets up must not keep a lost opponent from being noticed.
		static constexpr u32 datagrams_per_pass = 256;

		void receive_available(pbd::socket::handle receiving)
		{
			for (u32 count = 0; count < datagrams_per_pass && !peer.rx.stop.load(std::memory_order_acquire); ++count)
			{
				rx_packet packet;
				const auto received = pbd::peer_transport::receive(receiving, packet.bytes);
				const int n = received.size;
				const auto source = received.source;
				const auto arrival_us = received.arrival_us;
				if (received.status != pbd::socket::receive_status::bytes && received.status != pbd::socket::receive_status::too_large)
					break;
				peer.link.recovery.datagram(source == peer.link.target.load(), arrival_us);
				if (n <= 0)
				{
					peer.link.recovery.rejected(pbd::peer_diagnostics::rejection::format);
					continue;
				}
				pbd::peer_diagnostics::rejection rejected{};
				const auto authenticated = peer.link.auth.receive(std::span(reinterpret_cast<const u8*>(packet.bytes.data()), static_cast<usz>(n)), &rejected);
				if (!authenticated)
				{
					peer.link.recovery.rejected(rejected);
					continue; // Rejected traffic changes only its bounded counters, never liveness or what is accepted.
				}
				packet.auth_epoch = authenticated->epoch;
				std::memmove(packet.bytes.data(), authenticated->payload.data(), authenticated->payload.size());
				packet.arrival_us = arrival_us;
				packet.source = source;
				packet.size = static_cast<u16>(authenticated->payload.size());
				std::lock_guard lock(peer.rx.mutex);
				if (!peer.link.auth.current(packet.auth_epoch))
				{
					peer.link.recovery.rejected(pbd::peer_diagnostics::rejection::epoch);
					continue;
				}
				if (watch_peer)
				{
					const std::span bytes(reinterpret_cast<const u8*>(packet.bytes.data()), packet.size);
					// The current send target (learned or configured) counts; any other source only while learning may
					// still adopt it (before the first valid message from the target, or after 500 ms of silence from it).
					const auto target = peer.link.target.load();
					const bool local_route = peer.link.recovery.traffic().enabled &&
					                         (pbd::peer_endpoint::is_loopback(packet.source) || pbd::peer_endpoint::is_loopback(target));
					const bool source_ok = packet.source == target || peer.link.recovery.allows(packet.source, packet.auth_epoch, packet.arrival_us) ||
					                       (!local_route && peer.link.learn_endpoint && peer.link.auth.can_learn() && (!peer.link.target_confirmed.load(std::memory_order_relaxed) || (last_valid_us && packet.arrival_us > last_valid_us + 500000)));
					if (pbd::peer_message::is_end_message(bytes))
					{
						peer.link.recovery.rejected(pbd::peer_message::diagnostic_check(bytes, peer.role, peer.session));
						if (!source_ok)
							peer.link.recovery.rejected(pbd::peer_diagnostics::rejection::source);
						if (const auto end = pbd::peer_message::read_end(bytes, peer.role, peer.session);
							source_ok && end && !peer.link.terminal_idle.load(std::memory_order_acquire))
							peer_notice("peer_session_ended", end->reason, end->tick);
						continue; // An end message is never interpreted as inputs.
					}
					const auto check = pbd::peer_message::diagnostic_check(bytes, peer.role, peer.session);
					peer.link.recovery.rejected(check);
					if (!source_ok)
						peer.link.recovery.rejected(pbd::peer_diagnostics::rejection::source);
					if (source_ok && check == pbd::peer_diagnostics::rejection::none)
					{
						last_valid_us = packet.arrival_us;
						peer.link.last_valid_us.store(last_valid_us, std::memory_order_release);
						peer.link.watched_valid_us.store(last_valid_us, std::memory_order_release);
						// The echo tells whether this side's own sends under the key have reached the peer.
						peer.link.recovery.received(packet.auth_epoch, last_valid_us, pbd::peer_message::input_echo_us(bytes));
					}
				}

				if (peer.rx.queue.size() >= 8192)
				{
					peer.rx.overflow.fetch_add(1, std::memory_order_relaxed);
					continue;
				}
				peer.rx.queue.push_back(packet);
			}
		}

		void peer_notice(const char* reason, u32 remote_reason, u32 remote_tick)
		{
			// Set even if the record below cannot be written: a quit after this is never a lobby forfeit (finish).
			peer.link.stop_noticed.store(true, std::memory_order_release);
			if (peer_notice_written)
				return;
			if (write_peer_stop(peer, directory, reason, remote_reason, remote_tick, last_valid_us))
				pbd_session_log.warning("peer stop %s: peer role %u; host fail-stop requested", reason, 1 - peer.role);
			// A stall record written first already ends the session; this notice adds none.
			peer_notice_written = peer.link.stop_recorded.load(std::memory_order_acquire);
		}
	};
} // namespace pbd::session_runtime
