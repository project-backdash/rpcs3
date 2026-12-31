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
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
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
		poll_once(session_us());
	pbd::session_wait::recovering().store(false, std::memory_order_release);
}

void pbd::session_runtime::peer_receiver::reset_watch(u64 epoch) noexcept
{
	link.watch_no_key();
	target_heard_us = 0;
	key_epoch = epoch;
}

void pbd::session_runtime::peer_receiver::poll_once(u64 now_us)
{
	const auto active_epoch = link.auth.epoch();
	if (active_epoch != key_epoch || link.auth.retired() || link.terminal_idle(active_epoch))
		reset_watch(active_epoch);

	answer_for_a_still_game(now_us);

	// Service each path once before deciding expiry. Only an accepted packet can refresh the watch.
	const auto ready = pbd::socket::readable(sock, link.relay_socket.handle());
	// Nothing arrives while the wait fails, so the watches below end the match as they do for a silent opponent.
	if (ready.error && !std::exchange(wait_failure_logged, true))
		pbd_session_log.error("Netplay: the wait for datagrams failed (error %d)", ready.error);
	const bool direct_pending = ready.direct && receive_available(sock);
	if (!ready.direct && !ready.error)
		direct_clock.empty_us = now_us;
	const bool relay_pending = ready.local && receive_available(link.relay_socket.handle());
	if (!ready.local && !ready.error)
		relay_clock.empty_us = now_us;

	const char* timeout = timeout_at(now_us);
	if (timeout && (direct_pending || relay_pending))
	{
		// A batch boundary is not an empty socket. Give each unfinished path one final bounded drain
		// at the same deadline, so a flood cannot keep pushing the decision out.
		if (direct_pending)
			receive_available(sock);
		if (relay_pending)
			receive_available(link.relay_socket.handle());
		timeout = timeout_at(now_us);
	}
	if (pending_end || timeout)
		peer_notice(now_us, nullptr, timeout);
}

void pbd::session_runtime::peer_receiver::answer_for_a_still_game(u64 now_us)
{
	if (!watch_peer || pending_end || link.stop_noticed.load(std::memory_order_acquire) || link.auth.retired() || link.terminal_idle(key_epoch))
		return;
	std::array<u8, pbd::peer_auth::maximum_bytes> authenticated;
	usz size = 0;
	{
		auto& last = link.last_input;
		std::lock_guard lock(last.mutex);
		if (!last.size || last.epoch != key_epoch || now_us < last.sent_us + still_after_us || now_us < last.answered_us + answer_every_us)
			return;
		last.answered_us = now_us;
		const auto message = std::span(last.bytes).first(last.size);
		pbd::peer_message::renew_input(message, now_us);
		size = link.auth.send(message, authenticated);
	}
	if (size)
		link.send(std::span(authenticated).first(size), link.target.load());
}

const char* pbd::session_runtime::peer_receiver::timeout_at(u64 now_us)
{
	const bool idle = link.auth.retired() || link.terminal_idle(key_epoch);
	link.recovery.poll(now_us, idle);
	const auto recovery = link.recovery.traffic();
	const bool protected_match = recovery.enabled && link.auth.current(recovery.epoch);
	pbd::session_wait::recovering().store(protected_match && recovery.recovering, std::memory_order_release);
	if (idle || pending_end || rx.stop.load(std::memory_order_acquire) || !link.auth.current(key_epoch))
		return nullptr;
	if (protected_match)
		return link.recovery.expired(now_us) ? "peer_recovery_timeout" : nullptr;
	return watch_peer && pbd::session_health::receiver_silent(watched(), now_us) ? "peer_silence_timeout" : nullptr;
}

bool pbd::session_runtime::peer_receiver::receive_available(pbd::socket::handle receiving)
{
	auto& clock = receiving == sock ? direct_clock : relay_clock;
	for (u32 count = 0; count < datagrams_per_pass && !rx.stop.load(std::memory_order_acquire); ++count)
	{
		rx_packet packet;
		const auto received = pbd::peer_transport::receive(receiving, packet.bytes);
		const int n = received.size;
		const auto source = received.source;
		const auto arrival_us = received.arrival_us;
		if (received.status != pbd::socket::receive_status::bytes && received.status != pbd::socket::receive_status::too_large)
		{
			if (received.status == pbd::socket::receive_status::nothing)
				clock.empty_us = arrival_us;
			return received.status == pbd::socket::receive_status::peer_unavailable;
		}
		packet.backlog = clock.backlog(arrival_us, pbd::socket::wait_ms);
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
		std::unique_lock lock(rx.mutex);
		if (!link.auth.current(packet.auth_epoch))
		{
			link.recovery.rejected(pbd::peer_diagnostics::rejection::epoch);
			continue;
		}
		const auto target = link.target.load();
		const bool by_path = packet.source != target && packet.by_path(link.recovery);
		if (watch_peer)
		{
			// A set can install its key during the socket wait. Switch before judging its source
			// so the next pass cannot erase the first valid arrival under the new key.
			if (key_epoch != packet.auth_epoch)
				reset_watch(packet.auth_epoch);
			const std::span bytes(reinterpret_cast<const u8*>(packet.bytes.data()), packet.size);
			const bool source_ok = packet.source == target || by_path || link.may_learn(packet.source, target, target_heard_us, packet.arrival_us);
			if (pbd::peer_message::is_end_message(bytes))
			{
				link.recovery.rejected(pbd::peer_message::check_message_form(bytes, role, session));
				if (!source_ok)
					link.recovery.rejected(pbd::peer_diagnostics::rejection::source);
				if (const auto end = pbd::peer_message::read_end(bytes, role, session);
					source_ok && end && !link.terminal_idle(packet.auth_epoch))
				{
					lock.unlock(); // Publishing a file must not block the owner's queue poll.
					peer_notice(arrival_us, &*end);
				}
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

		enqueue(rx, [&]
			{
				rx.queue.push_back(packet);
			});
	}
	return true;
}

void pbd::session_runtime::peer_receiver::peer_notice(u64 now_us, const pbd::peer_message::end_message* end, const char* timeout)
{
	if (end && !pending_end)
	{
		// An accepted end stands even if its file needs another attempt. Silence and recovery expiry can clear.
		link.stop_noticed.store(true, std::memory_order_release);
		pending_end = *end;
		end_heard_us = watched();
	}
	if (!pending_end && !timeout)
		return;
	if (!link.stop_recorded.load(std::memory_order_acquire) && now_us >= retry_us)
	{
		const char* reason = pending_end ? "peer_session_ended" : timeout;
		if (write_peer_stop(link, role, session, directory, reason, pending_end ? pending_end->reason : ~0u,
				pending_end ? pending_end->tick : ~0u, pending_end ? end_heard_us : watched(), [&]
				{
					// The owner can retire the key or close the set while the file is being prepared.
					return pending_end || timeout_at(now_us);
				}))
			pbd_session_log.warning("peer stop %s: peer role %u; host fail-stop requested", reason, 1 - role);
		retry_us = now_us + 100'000;
	}
	// A stall record written first already ends the session; this notice adds none.
	if (link.stop_recorded.load(std::memory_order_acquire))
		pending_end.reset();
}

void pbd::session_runtime::start_peer_receiver(const checkpoint_state& checkpoint, const session_state& session, peer_state& peer)
{
	if (peer.enabled)
	{
		peer.rx.thread = pbd::launcher_files::start_workers([&]
			{
				return std::thread(&peer_receiver::run, peer_receiver{peer.link, peer.rx, peer.role, peer.session, checkpoint.capture_directory,
															static_cast<pbd::socket::handle>(peer.link.socket_handle), session.enabled && session.failstop});
			});
	}
}
#endif
