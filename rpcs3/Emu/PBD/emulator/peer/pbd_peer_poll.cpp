// At each boundary peer_poll_steps takes the datagrams the receive thread queued, checks them and keeps the inputs,
// digests, endpoint, round trip and progress they carry.
#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/core/display/pbd_live_stats.h"
#include "Emu/PBD/core/peer/pbd_peer_auth.h"
#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/peer/pbd_transport_rows.h"
#include "Emu/PBD/core/session/pbd_session_history.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <span>
#include <utility>

#if defined(_WIN32) || defined(__linux__)
namespace pbd::session_runtime
{
	struct peer_poll_steps
	{
		peer_session& owner;
		const u32 boundary;
		peer_state& peer = owner.match.peer;
		tick_rows& rows = owner.engine.rows;
		session_state& session = owner.engine.session;
		pbd::live_stats::publisher* const stats = owner.engine.shown_stats(); // null when this run publishes none
		const u32& next_index = owner.engine.next_index;
		// The record writer's progress, which bounds the rows that may be claimed again.
		const std::atomic<u32>& written_through = owner.engine.written_through;
		const bool traced = !!owner.engine.trace;
		std::array<char, pbd::peer_auth::maximum_bytes> buffer{};
		enum class message_action
		{
			keep,
			ignore,
			stop
		};

		// At most this many datagrams in one poll: more than a second of the fastest resends on two paths. A longer queue, left
		// by a long pause or by a PC that floods the link, is worked off by the next polls, not within one frame.
		static constexpr u32 datagrams_per_poll = 256;

		void run()
		{
			for (u32 count = 0; count < datagrams_per_poll; ++count)
			{
				pbd::peer_endpoint::endpoint from{};
				u64 arrival_us = 0, auth_epoch = 0;
				const int got = take(from, arrival_us, auth_epoch);
				if (got == retired_key)
					continue;
				if (got == queue_empty)
					break;
				// Only this thread changes the target (endpoint learning below), so one read serves both source checks.
				const auto target = peer.link.target.load();
				pbd::peer_message::input_message m;
				const u32 first = boundary >= max_updates ? boundary - (max_updates - 1) : 0u;
				const auto status = pbd::peer_message::read_session_input(std::span(reinterpret_cast<const u8*>(buffer.data()), static_cast<usz>(got)),
					peer.role, peer.session,
					{first, rows.extent(), boundary, peer_state::confirmation_state::pending_hash_window, session.segments.number}, m);
				const auto action = classify_message(from, target, arrival_us, status);
				if (action == message_action::ignore)
					continue;
				if (action == message_action::stop)
					break;
				if (!check_message_digests(m))
					break;
				keep_message_segments(m);
				if (adopt_endpoint(from, target, arrival_us))
				{
					// A valid message from the (possibly just learned) target pins it; later sources are dropped above.
					peer.link.target_confirmed.store(true, std::memory_order_relaxed);
					peer.link.target_heard_us = arrival_us;
				}
				observe_round_trip(m, arrival_us, auth_epoch, from);
				keep_reported_delay(m);
				if (!adopt_announced_delay(m))
					break;
				keep_reported_advantage(m);
				store_inputs(m);
				observe_peer_boundary(m);
				confirm_state(m);
				if (peer.fault)
					break;
			}
		}

		// The fault that ends the session on a datagram from the other PC that is no message of this session; none for a valid
		// one.
		static const char* fault_of(pbd::peer_message::input_check status)
		{
			using pbd::peer_message::input_check;
			switch (status)
			{
			case input_check::valid: return nullptr;
			case input_check::bad_message: return "peer_bad_message";
			case input_check::other_version: return "peer_version_mismatch";
			case input_check::bad_length: return "peer_bad_length";
			case input_check::other_session: return "peer_session_mismatch";
			case input_check::bad_confirmed: return "peer_confirmed_tick_invalid";
			}
			return nullptr;
		}

		message_action classify_message(
			const pbd::peer_endpoint::endpoint& from, const pbd::peer_endpoint::endpoint& target, u64 arrival_us, pbd::peer_message::input_check status)
		{
			using pbd::peer_message::input_check;
			const bool tagged = status == input_check::valid;
			// A datagram from anywhere but the current target is dropped before use, unless its address is accepted.
			if (from != target && !(tagged && peer.link.accepts(from, target, peer.link.auth.epoch(), peer.link.target_heard_us, arrival_us)))
			{
				// Without learning a message of THIS session from another source is still a named fault, not a silent stall.
				if (tagged && !peer.link.learn_endpoint)
				{
					peer.fault = "peer_unexpected_source";
					return message_action::stop;
				}
				// Visible without the peer_end record (a stopped session never writes it): first drop and every 512th.
				if (peer.link.dropped_foreign++ % 512 == 0)
				{
					pbd_session_log.warning("Netplay: dropped a datagram from %s (not the pinned peer; %u dropped so far, %s)",
						pbd::peer_endpoint::text(from), peer.link.dropped_foreign,
						tagged                               ? "right session tag" :
						status == input_check::other_session ? "wrong session tag" :
						status == input_check::other_version ? "another protocol version" :
															   "malformed");
				}
				return message_action::ignore;
			}
			if (const char* fault = fault_of(status))
			{
				peer.fault = fault;
				return message_action::stop;
			}
			return message_action::keep;
		}

		bool check_message_digests(const pbd::peer_message::input_message& m)
		{
			auto& digests = session.digests;
			// The other PC's setup digest, once, for the reports.
			if (m.digests.state_segment == 1 && !std::exchange(digests.peer_setup_recorded, true))
			{
				const auto text = pbd::json::object_writer{}
				                      .string("type", "peer_setup_digest")
				                      .integer("digest", m.digests.state)
				                      .line();
				peer.file.write(text.data(), text.size());
			}
			digests.receive(m.digests);
			if (const char* guard = digests.mismatch())
			{
				if (digests.segment.differs())
					pbd_session_log.error("Session: segment %u state digest %08x differs from the other peer's %08x.", digests.segment.number - 1,
						digests.segment.value, digests.segment.peer_value());
				peer.fault = guard;
				return false;
			}
			return true;
		}

		void keep_message_segments(const pbd::peer_message::input_message& m)
		{
			// The other peer's exit gate (ready index by gated segment; recorded-through index by its current segment).
			if (const u32 gate_seg = m.gate.segment, gate_ready = m.gate.ready; gate_seg && gate_ready)
				session.gate.peer_ready.keep({.number = gate_seg, .value = gate_ready});
			if (const u32 sender_seg = m.segment.number; sender_seg)
			{
				auto& through = session.gate.peer_through.slot(sender_seg);
				if (through.number != sender_seg)
					through = {.number = sender_seg, .value = m.gate.through};
				else
					through.value = std::max(through.value, m.gate.through);
			}
			// The other peer's session segment and the one before it (first index, scene, counter, rank stakes, PLAYER DATA numbers),
			// kept by segment number.
			if (const u32 segment = m.segment.number; segment)
			{
				auto& peer_segments = session.segments.peer;
				peer_segments.keep({.number = segment,
					.index = m.segment.first_index,
					.scene = m.segment.scene,
					.counter = m.segment.counter,
					.rank_stakes = m.segment.rank_stakes,
					.records = m.segment.records,
					.look_slot = m.segment.look_slot});
				if (segment > 1)
					peer_segments.keep({.number = segment - 1,
						.index = m.segment.prev_first_index,
						.scene = m.segment.prev_scene,
						.counter = m.segment.prev_counter,
						.rank_stakes = m.segment.prev_rank_stakes,
						.records = m.segment.prev_records,
						.look_slot = m.segment.prev_look_slot});
				session.segments.peer_newest = std::max(session.segments.peer_newest, segment);
			}
		}

		// The address of a message that classify_message kept. True when it is the send target, or has just become it.
		bool adopt_endpoint(const pbd::peer_endpoint::endpoint& from, const pbd::peer_endpoint::endpoint& target, u64 arrival_us)
		{
			// A staged route may deliver this same game's input, but only a separate current-context commit changes the target.
			if (peer.link.recovery.allows(from, peer.link.auth.epoch(), arrival_us))
			{
				peer.link.recovery.prove(from, peer.link.auth.epoch(), arrival_us);
				return from == target;
			}
			// A valid message from another address:port is the same peer behind NAT or a VPN; follow it.
			if (from != target)
			{
				peer.link.learn(from, arrival_us);
				// The address field holds the endpoint's private label, never the address; scope still says whether the new path is
				// on this PC, a private network or the internet.
				const auto text = pbd::json::object_writer{}
				                      .string("type", "peer_endpoint")
				                      .integer("boundary", boundary)
				                      .string("address", pbd::peer_endpoint::private_label(from))
				                      .integer("port", pbd::peer_endpoint::host_port(from))
				                      .string("scope", pbd::peer_endpoint::scope(from))
				                      .line();
				peer.file.write(text.data(), text.size());
			}
			return true;
		}

		// Round trip through the actual path. The peer echoes this peer's newest timestamp and how long it held it.
		void observe_round_trip(const pbd::peer_message::input_message& m, u64 arrival_us, u64 auth_epoch, const pbd::peer_endpoint::endpoint& from)
		{
			// The arrival stamp, not the time of this poll, so round trips and echo ages are those of the path.
			peer.link.last_recv_send_us = m.sync.send_us;
			peer.link.last_recv_at_us = arrival_us;
			const u64 echo_us = m.sync.echo_us, echo_age_us = m.sync.echo_held_us;
			// Echoes held a second or more and round trips of two seconds or more are not path measurements and are
			// left out.
			constexpr u64 max_echo_held_us = 1'000'000, max_round_trip_us = 2'000'000;
			if (!echo_us || echo_age_us >= max_echo_held_us || arrival_us < echo_us + echo_age_us)
				return;
			const u64 rtt = arrival_us - echo_us - echo_age_us;
			if (rtt >= max_round_trip_us)
				return;
			peer.rtt.last_us = rtt;
			peer.rtt.min_us = std::min(peer.rtt.min_us, rtt);
			peer.rtt.max_us = std::max(peer.rtt.max_us, rtt);
			peer.rtt.sum_us += rtt;
			peer.rtt.count++;
			peer.rtt.ring[peer.rtt.ring_count++ % peer.rtt.ring.size()] = static_cast<u32>(rtt);
			if (stats)
				stats->rtt(rtt);
			if (boundary < peer.rtt.logged + 60)
				return;
			peer.rtt.logged = boundary;
			// Date the packet at arrival, not at this poll; the receive queue can be delayed.
			const auto poll_us = session_us();
			const auto wall_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
			if (auth_epoch && wall_us > 0 && poll_us >= arrival_us && poll_us - arrival_us < static_cast<u64>(wall_us))
				peer.link.recovery.sample_rtt(from, auth_epoch, echo_us, arrival_us,
					(static_cast<u64>(wall_us) - (poll_us - arrival_us)) / 1000, rtt);
			const auto text = pbd::transport_rows::round_trip(boundary, rtt);
			peer.file.write(text.data(), text.size());
		}

		// The input delay and the deepest rollback the sender reports for its own seat, from its newest message.
		void keep_reported_delay(const pbd::peer_message::input_message& m)
		{
			const u32 reported = pbd::set_delay::current(m.sync.delay_announce);
			if (!reported || m.sync.send_us <= peer.delay.remote_reported_us)
				return;
			peer.delay.remote_reported_us = m.sync.send_us;
			peer.delay.remote_reported = reported;
			peer.delay.remote_rollback = pbd::set_delay::rollback(m.sync.delay_announce);
			if (stats)
			{
				stats->peer_delay(reported);
				stats->peer_rollback(peer.delay.remote_rollback);
			}
			check_reported_delay(reported);
		}

		// Role 1 starts at the delay role 0 announces (delay + 1). With per-seat delay each seat opens at its own delay, and
		// role 0's opening byte is not an announcement for role 1.
		bool adopt_announced_delay(const pbd::peer_message::input_message& m)
		{
			const u32 announce = pbd::set_delay::opening(m.sync.delay_announce);
			if (peer.role != 1 || peer.delay.per_seat || !peer.delay.automatic || !announce || peer.delay.announce)
				return true;
			// Role 1 takes no delay above what it would choose itself: its cap for an automatic delay, or its configured
			// delay if higher.
			const u32 own_cap = std::max<u32>(pbd::set_delay::auto_top,
				peer.delay.forced >= 0 ? static_cast<u32>(peer.delay.forced) : 0u);
			if (announce > own_cap + 1)
			{
				peer.fault = "peer_bad_delay_announce";
				return false;
			}
			peer.delay.announce = announce;
			return true;
		}

		// The peer's own estimate of how far ahead it runs, in thousandths of a tick. A real session stays within a few
		// ticks; the clamp keeps one bad report from pinning the time sync for the rest of the session.
		void keep_reported_advantage(const pbd::peer_message::input_message& m)
		{
			constexpr s32 max_advantage_milli = 32'000;
			peer.sync.remote_adv_milli = std::clamp<s32>(m.sync.advantage_milli, -max_advantage_milli, max_advantage_milli);
			peer.sync.remote_adv_valid = m.sync.advantage_valid == 1;
		}

		// A locked set: once this seat's delay is in effect, the other seat must report the same agreed delay. Counted only; a
		// first mismatch is logged.
		void check_reported_delay(u32 reported)
		{
			if (!peer.delay.locked || (peer.delay.automatic && !peer.delay.applied) || reported == peer.delay.input_delay + 1)
				return;
			if (!peer.delay.mismatch++)
			{
				const auto text = pbd::json::object_writer{}
				                      .string("type", "peer_delay_mismatch")
				                      .integer("boundary", boundary)
				                      .integer("agreed", peer.delay.input_delay)
				                      .integer("reported", reported - 1)
				                      .line();
				peer.file.write(text.data(), text.size());
			}
		}

		void store_inputs(const pbd::peer_message::input_message& m)
		{
			for (u32 k = 0; k < m.count && !peer.fault; k++)
			{
				const auto [t, value] = m.inputs[k];
				if (t >= rows.extent())
				{
					peer.fault = "peer_bad_tick";
					break;
				}
				if (rows.session_history_rolling)
				{
					if (!pbd::session_history::buffer<u8, max_updates>::retained(t, next_index))
						continue;
					if (std::uint64_t{t} > std::uint64_t{boundary} + max_updates / 2 ||
						!pbd::session_history::buffer<u8, max_updates>::reclaimable(t, history_retired(rows, written_through, traced, peer)))
					{
						peer.fault = "peer_history_window_invalid";
						break;
					}
				}
				if (rows.peer_remote_arrival[t] < 0)
				{
					if (static_cast<s32>(t) > peer.confirmation.remote_newest)
						peer.confirmation.remote_newest = static_cast<s32>(t);
					rows.peer_remote_value.claim(t) = value;
					rows.peer_remote_arrival.claim(t) = static_cast<s32>(boundary);
					peer.link.received++;
				}
				else if (rows.peer_remote_value[t] != value)
					peer.fault = "peer_conflicting_duplicate";
				else
					peer.link.duplicates++;
			}
		}

		// The sender's boundary, for the frame-advantage estimate. A PC sends a boundary's input before it runs it, so one past
		// the inputs that have arrived is no measure of its game.
		void observe_peer_boundary(const pbd::peer_message::input_message& m)
		{
			auto& sync = peer.sync;
			sync.inputs_end = std::max(sync.inputs_end, peer.confirmation.scan_from);
			while (rows.peer_remote_arrival[sync.inputs_end] >= 0)
				sync.inputs_end++;
			const u32 remote_boundary = m.sync.boundary;
			if (remote_boundary > sync.inputs_end)
				return;
			if (stats)
				stats->remote_boundary(remote_boundary); // datagram loss for the net overlay
			// The FIRST datagram of a boundary is sent at its start; later ones (hold resends, the pass after a
			// correction) carry the same boundary at a later time and must not move the stamp.
			if (remote_boundary > sync.remote_boundary || !sync.remote_boundary_us)
			{
				sync.remote_boundary = remote_boundary;
				sync.remote_boundary_us = peer.link.last_recv_at_us;
			}
		}

		void confirm_state(const pbd::peer_message::input_message& m)
		{
			const s32 confirmed = m.confirmed;
			if (confirmed > peer.confirmation.remote_confirmed || !peer.confirmation.remote_confirmed_us)
			{
				peer.confirmation.remote_confirmed = std::max(peer.confirmation.remote_confirmed, confirmed);
				peer.confirmation.remote_confirmed_us = peer.link.last_recv_at_us;
			}
			if (!peer.fault && confirmed >= 0 && owner.states().awaits(confirmed))
			{
				const std::array<u64, 3>& hashes = m.combat;
				if (confirmed <= peer.confirmation.confirmed)
				{
					owner.states().record(boundary, confirmed, hashes, false);
				}
				else
				{
					// The other peer is ahead; keep its hash (ring by tick) until this peer confirms that tick.
					const u32 slot = static_cast<u32>(confirmed) % peer.confirmation.pending_hash_tick.size();
					peer.confirmation.pending_hash_tick[slot] = static_cast<u32>(confirmed) + 1u; // 0 means empty; the receive check bounded the tick.
					peer.confirmation.pending_hash[slot] = hashes;
				}
			}
		}

		// What take() returns instead of a size: nothing is queued, or the datagram was sealed with a key that is gone.
		static constexpr int queue_empty = 0, retired_key = -2;

		// One datagram with its arrival time, from the receive thread's queue. Returns its size.
		int take(pbd::peer_endpoint::endpoint& source, u64& arrival_us, u64& auth_epoch)
		{
			std::lock_guard lock(peer.rx.mutex);
			if (peer.rx.queue.empty())
				return queue_empty;
			const auto& packet = peer.rx.queue.front();
			if (!peer.link.auth.current(packet.auth_epoch))
			{
				peer.link.recovery.rejected(pbd::peer_diagnostics::rejection::epoch);
				peer.rx.queue.pop_front();
				return retired_key;
			}
			const int n = packet.size;
			std::memcpy(buffer.data(), packet.bytes.data(), packet.size);
			source = packet.source;
			arrival_us = packet.arrival_us;
			auth_epoch = packet.auth_epoch;
			peer.rx.queue.pop_front();
			return n;
		}
	};
} // namespace pbd::session_runtime
#endif

void pbd::session_runtime::peer_session::poll([[maybe_unused]] u32 boundary)
{
#if defined(_WIN32) || defined(__linux__)
	follow_path_commands(match.peer, match.lobby.channel.get());
	peer_poll_steps{*this, boundary}.run();
#endif
}
