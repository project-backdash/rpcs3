#pragma once

#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/session/pbd_session_health.h"
#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"

#include <mutex>
#include <utility>
#include <functional>

namespace pbd::peer_recovery
{
	using endpoint = pbd::peer_endpoint::endpoint;

	struct input_windows
	{
		std::uint32_t next = 0;
		std::uint32_t gap_end = 0; // the ticks below it that the other PC lacks are being sent again
		bool resend_turn = false;
		bool current_probe = false, resend_probe = false;

		std::pair<std::uint32_t, std::uint32_t> choose(std::uint32_t boundary, std::uint32_t last,
			std::int32_t confirmed, std::uint64_t progress_us, std::uint64_t now_us, std::uint32_t segment_first = 0) noexcept;
		std::optional<endpoint> resend_target(std::optional<endpoint> candidate, std::optional<endpoint> previous) noexcept;
	};
	bool refresh_at_handshake(bool handshake, bool in_draw, bool recovering, bool modal) noexcept;
	struct context
	{
		std::string session_id, set_id;
		std::uint32_t peer_session = 0;
		std::uint64_t epoch = 0;
		bool operator==(const context&) const = default;
	};
	enum class operation
	{
		stage,
		commit,
		cancel
	};
	enum class wait_result
	{
		pending,
		deadline,
		recovery_exhausted
	};
	// Before the first valid input the caller's own limit applies. After contact a loading screen
	// has a fixed deadline from entry. Other waits get one recovery lease from entry or first contact.
	struct wait_limit
	{
		std::uint64_t unheard_us;
		std::uint64_t load_us = 0;
	};
	inline constexpr wait_limit session_start{180'000'000};
	inline constexpr wait_limit scene_barrier{120'000'000, 120'000'000};
	inline constexpr wait_limit exit_gate{60'000'000, scene_barrier.load_us};
	inline constexpr wait_limit opening_input{300'000'000}, input_hold{60'000'000};
	struct command
	{
		context identity;
		std::uint64_t serial = 0;
		operation action = operation::stage;
		std::uint64_t proposal = 0;
		std::string address{};
		std::uint16_t port = 0;
	};
	pbd::json::result<command> parse(std::string_view text, std::uint64_t expected_serial);
	struct status
	{
		pbd::peer_diagnostics::counters socket;
		context identity;
		std::optional<pbd::session_health::progress> progress;
		endpoint active{}, candidate{}, previous{};
		std::uint64_t previous_until_us = 0;
		// Diagnostic only. A round trip crossing a route change cannot describe either path.
		std::uint64_t sample_since_us = 0, sample_arrival_us = 0, sample_unix_ms = 0, sample_rtt_us = 0;
		std::uint64_t sequence = 0, request_id = 0, command_serial = 0, proposal = 0, verified_proposal = 0, active_proposal = 0;
		std::uint64_t started_us = 0, last_valid_us = 0, recovery_started_us = 0, paused_us = 0;
		std::uint64_t candidate_started_us = 0, candidate_proof_us = 0;
		// Under the current key: this side's first sealed send (sent) and the peer's first valid input (heard), and whether
		// the peer's inputs carry an echo of a send time (echoed) and of one of this side's sends under the key (answered).
		std::uint64_t first_sent_us = 0, heard_us = 0;
		std::uint16_t local_port = 0;
		std::uint16_t relay_local_port = 0;
		bool enabled = false, recovering = false, sent = false, heard = false, echoed = false, answered = false;
		const char* command_result = "none";
		const char* reason = "";
	};
	// Only current-key input proves a candidate; staging leaves the active route and game state unchanged.
	class state
	{
		mutable std::mutex mutex;
		status value;
		// These are asked under the lock.
		bool unanswered() const
		{
			return value.sent && value.echoed && !value.answered;
		}
		bool path_fault(std::uint64_t now) const;
		bool proof_expired(std::uint64_t now) const;
		static bool unicast(const endpoint& target);

	public:
		void send_result(bool ok, std::uint32_t error);
		void datagram(bool matches, std::uint64_t now);
		void rejected(pbd::peer_diagnostics::rejection reason);
		struct traffic_status
		{
			bool enabled, recovering;
			std::uint64_t epoch, sequence, command_serial;
		};
		traffic_status traffic() const;
		// The record writer must still reach its freeze deadline if a network owner stops under this mutex.
		std::optional<traffic_status> try_traffic() const;
		bool matches(std::string_view session, std::string_view set, std::uint32_t peer, std::uint64_t epoch) const;
		void learned(const endpoint& target, std::uint64_t now);
		// The regular health writer already publishes this status. Losing a telemetry sample to contention is fine.
		void sample_rtt(const endpoint& source, std::uint64_t epoch, std::uint64_t echo, std::uint64_t arrival,
			std::uint64_t unix_ms, std::uint64_t rtt);
		void configure(context identity, endpoint active, std::uint64_t now, std::uint16_t local_port = 0, std::uint16_t relay_local_port = 0);
		status get() const;
		std::optional<status> try_get() const;
		void observe_progress(std::string_view session, std::string_view set, std::uint32_t peer, std::uint64_t epoch,
			std::optional<pbd::session_health::progress> progress);
		// echo_us: the peer's echo of the newest send time it has received from this side,
		// when known.
		void received(std::uint64_t epoch, std::uint64_t now, std::optional<std::uint64_t> echo_us = {});
		void sent(std::uint64_t epoch, std::uint64_t now);
		void poll(std::uint64_t now, bool idle = false);
		std::uint64_t paused(std::uint64_t now) const;
		std::uint64_t wait_elapsed(std::uint64_t start, std::uint64_t now, std::uint64_t initial_credit) const;
		bool expired(std::uint64_t now) const;
		// Without path recovery only the receiver watches for valid input on the current link.
		wait_result timeout(std::uint64_t start, std::uint64_t now, wait_limit limit, std::uint64_t initial_credit, bool watched_input = false) const;
		// When the peer's first valid input under the current key arrived on a protected link; nothing before that.
		std::optional<std::uint64_t> heard_at() const;
		// A queued input from a candidate belongs to that proposal until the owner takes it.
		bool allows(const endpoint& source, std::uint64_t epoch, std::uint64_t now, std::uint64_t* proposal = nullptr) const;
		std::optional<endpoint> previous(std::uint64_t epoch, std::uint64_t now) const;
		std::optional<endpoint> probe(std::uint64_t epoch) const;
		bool prove(const endpoint& source, std::uint64_t epoch, std::uint64_t now = 0);
		void refuse(std::uint64_t serial, const char* reason);
		// Publication runs under the recovery lock. It must not block or reenter this state.
		bool apply(const command& request, std::optional<endpoint> target = {}, std::function<void(const endpoint&)> publish = {}, std::uint64_t now = 0);
	};
	// Before peerHeard, lastValidReceiveAgoMs dates from the first send, or key installation if unsent.
	// sent and sentAgoMs let the launcher compare what both peers accepted and detect a route carrying no input either way.
	std::string status_json(const status& value, std::uint64_t now);
} // namespace pbd::peer_recovery
