#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_receiver.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/session/pbd_session_health.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/platform/pbd_peer_endpoint.h"
#include "Emu/PBD/platform/pbd_socket.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

#include <chrono>
#include <cstring>
#include <mutex>
#include <span>
#include <utility>

#if defined(_WIN32) || defined(__linux__)
void pbd::session_runtime::peer_receiver::run()
{
	while (!rx.stop.load(std::memory_order_acquire))
	{
		const u64 now_us = session_us();
		const auto active_epoch = link.auth.epoch();
		// A completed authenticated set is quiescent until its fresh next key arrives.
		if (active_epoch != key_epoch || link.auth.retired() || link.terminal_idle.load(std::memory_order_acquire))
		{
			link.watch_no_key();
			target_heard_us = 0;
		}
		key_epoch = active_epoch;
		link.recovery.poll(now_us, link.auth.retired() || link.terminal_idle.load(std::memory_order_acquire));
		const auto recovery = link.recovery.traffic();
		const bool protected_match = recovery.enabled && link.auth.current(recovery.epoch);
		pbd::session_wait::recovering().store(protected_match && recovery.recovering, std::memory_order_release);
		if (protected_match && link.recovery.expired(now_us))
			peer_notice("peer_recovery_timeout", ~0u, ~0u);
		if (const u64 last_valid_us = watched();
			watch_peer && !protected_match && last_valid_us && now_us - last_valid_us >= pbd::session_health::peer_silence_us)
			peer_notice("peer_silence_timeout", ~0u, ~0u);

		const auto ready = pbd::socket::readable(sock, link.relay_socket.handle());
		// Nothing arrives while the wait fails, so the watches above end the match as they do for a silent opponent.
		if (ready.error && !std::exchange(wait_failure_logged, true))
			pbd_session_log.error("Netplay: the wait for datagrams failed (error %d)", ready.error);
		if (ready.direct)
			receive_available(sock);
		if (ready.local)
			receive_available(link.relay_socket.handle());
	}
	pbd::session_wait::recovering().store(false, std::memory_order_release);
}

void pbd::session_runtime::peer_receiver::receive_available(pbd::socket::handle receiving)
{
	for (u32 count = 0; count < datagrams_per_pass && !rx.stop.load(std::memory_order_acquire); ++count)
	{
		rx_packet packet;
		const auto received = pbd::peer_transport::receive(receiving, packet.bytes);
		const int n = received.size;
		const auto source = received.source;
		const auto arrival_us = received.arrival_us;
		if (received.status != pbd::socket::receive_status::bytes && received.status != pbd::socket::receive_status::too_large)
			break;
		link.recovery.datagram(source == link.target.load(), arrival_us);
		if (n <= 0)
		{
			link.recovery.rejected(pbd::peer_diagnostics::rejection::format);
			continue;
		}
		pbd::peer_diagnostics::rejection rejected{};
		const auto authenticated = link.auth.receive(std::span(reinterpret_cast<const u8*>(packet.bytes.data()), static_cast<usz>(n)), &rejected);
		if (!authenticated)
		{
			link.recovery.rejected(rejected);
			continue; // Rejected traffic changes only its bounded counters, never liveness or what is accepted.
		}
		packet.auth_epoch = authenticated->epoch;
		std::memmove(packet.bytes.data(), authenticated->payload.data(), authenticated->payload.size());
		packet.arrival_us = arrival_us;
		packet.source = source;
		packet.size = static_cast<u16>(authenticated->payload.size());
		std::lock_guard lock(rx.mutex);
		if (!link.auth.current(packet.auth_epoch))
		{
			link.recovery.rejected(pbd::peer_diagnostics::rejection::epoch);
			continue;
		}
		if (watch_peer)
		{
			const std::span bytes(reinterpret_cast<const u8*>(packet.bytes.data()), packet.size);
			const auto target = link.target.load();
			const bool source_ok = link.accepts(packet.source, target, packet.auth_epoch, target_heard_us, packet.arrival_us);
			if (pbd::peer_message::is_end_message(bytes))
			{
				link.recovery.rejected(pbd::peer_message::check_message_form(bytes, role, session));
				if (!source_ok)
					link.recovery.rejected(pbd::peer_diagnostics::rejection::source);
				if (const auto end = pbd::peer_message::read_end(bytes, role, session);
					source_ok && end && !link.terminal_idle.load(std::memory_order_acquire))
					peer_notice("peer_session_ended", end->reason, end->tick);
				continue; // An end message is never interpreted as inputs.
			}
			const auto form = pbd::peer_message::check_message_form(bytes, role, session);
			link.recovery.rejected(form);
			if (!source_ok)
				link.recovery.rejected(pbd::peer_diagnostics::rejection::source);
			if (source_ok && form == pbd::peer_diagnostics::rejection::none)
			{
				link.heard(packet.arrival_us);
				if (packet.source == target)
					target_heard_us = packet.arrival_us;
				// The echo tells whether this side's own sends under the key have reached the peer.
				link.recovery.received(packet.auth_epoch, packet.arrival_us, pbd::peer_message::input_echo_us(bytes));
			}
		}

		if (rx.queue.size() >= queued_datagrams)
		{
			rx.overflow.fetch_add(1, std::memory_order_relaxed);
			continue;
		}
		rx.queue.push_back(packet);
	}
}

void pbd::session_runtime::peer_receiver::peer_notice(const char* reason, u32 remote_reason, u32 remote_tick)
{
	// Set even if the record below cannot be written: a quit after this is never a lobby forfeit (finish).
	link.stop_noticed.store(true, std::memory_order_release);
	if (peer_notice_written)
		return;
	if (write_peer_stop(link, role, session, directory, reason, remote_reason, remote_tick, watched()))
		pbd_session_log.warning("peer stop %s: peer role %u; host fail-stop requested", reason, 1 - role);
	// A stall record written first already ends the session; this notice adds none.
	peer_notice_written = link.stop_recorded.load(std::memory_order_acquire);
}

void pbd::session_runtime::start_peer_receiver(const checkpoint_state& checkpoint, const session_state& session, peer_state& peer)
{
	if (peer.enabled)
	{
		peer.rx.thread = std::thread(
			[&checkpoint, &session, &peer]
			{
				peer_receiver{peer.link, peer.rx, peer.role, peer.session, checkpoint.capture_directory,
					static_cast<pbd::socket::handle>(peer.link.socket_handle), session.enabled && session.failstop}
					.run();
			});
	}
}
#endif
