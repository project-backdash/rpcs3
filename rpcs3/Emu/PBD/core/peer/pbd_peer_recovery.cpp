#include "Emu/PBD/core/peer/pbd_peer_recovery.h"

#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"

#include <algorithm>

namespace pbd::peer_recovery
{
	namespace
	{
		// How long one recovery, or a blocked input or start wait after contact, may last. Past it the set ends with a named
		// reason, so neither player sits in front of a stopped game for good. Resends and recovery itself never extend it.
		constexpr std::uint64_t recovery_lease_us = 90'000'000;

		// A candidate path counts as proven only while its newest authenticated input is at most this old, so a commit never
		// switches to a path that has gone silent since.
		constexpr std::uint64_t proof_lifetime_us = 1'000'000;

		// After a commit the path left behind still delivers and is still sent to for this long: the other PC may commit later.
		constexpr std::uint64_t previous_path_us = 60'000'000;
	} // namespace

	std::pair<std::uint32_t, std::uint32_t> input_windows::choose(std::uint32_t boundary, std::uint32_t last,
		std::int32_t confirmed, std::uint64_t progress_us, std::uint64_t now_us, std::uint32_t segment_first) noexcept
	{
		constexpr auto reach = peer_message::max_inputs - 1;
		// A jump in the lead can fix more than one packet at once. Start with the oldest unsent word.
		// Only segment agreement closes skipped ticks. Advancing a boundary on a resend does not.
		next = next ? std::max(next, segment_first) : boundary;
		last = std::min(last, next + reach);
		const auto first = last >= reach ? last - reach : 0;
		// A tick lost in all 16 datagrams would never be resent. After 250 ms without progress,
		// alternate the current window with the 16 ticks after the other PC's confirmation. A load can leave a gap of many
		// windows, and each one that arrives is progress: go on without another 250 ms until the whole gap is confirmed.
		const auto needed = static_cast<std::uint32_t>(confirmed) + 1;
		if (progress_us && now_us - progress_us > 250'000)
			gap_end = std::max(gap_end, first);
		resend_turn = needed < std::min(first, gap_end) && !resend_turn;
		if (resend_turn)
			return {needed, needed + reach};
		next = std::max(next, last + 1);
		return {first, last};
	}

	std::optional<endpoint> input_windows::resend_target(std::optional<endpoint> candidate, std::optional<endpoint> previous) noexcept
	{
		// At 100Hz a hold must emit at most two authentication sequences per poll. Three routes would age a
		// 250ms candidate out of the 64-packet replay window while the active route is faster.
		if (candidate && previous)
		{
			// Alternating per packet would send all the older words to just one path.
			auto& turn = resend_turn ? resend_probe : current_probe;
			turn = !turn;
			return turn ? candidate : previous;
		}
		return candidate ? candidate : previous;
	}

	bool refresh_at_handshake(bool handshake, bool in_draw, bool recovering, bool modal) noexcept
	{
		return handshake && !in_draw && recovering && modal;
	}

	pbd::json::result<command> parse(std::string_view text, std::uint64_t expected_serial)
	{
		using namespace pbd::json;
		const auto parsed = json_parser(text, 64, 4096, 256).parse();
		if (!parsed.value || parsed.value->kind != json_kind::object)
			return {{}, "invalid_document"};
		const auto& value = *parsed.value;
		for (const auto& [name, unused] : value.fields)
			if (name != "schema" && name != "sessionId" && name != "setId" && name != "peerSession" && name != "keyEpoch" &&
				name != "serial" && name != "operation" && name != "proposalSerial" && name != "address" && name != "port")
				return {{}, "unknown_field"};
		command out;
		std::uint64_t peer = 0, port = 0;
		if (!is(value.find("schema"), "pbd-network-path-1") || !identifier(value.find("sessionId")) ||
			!identifier(value.find("setId")) || !number(value.find("peerSession"), 1, 0xffffffffu, peer) ||
			!number(value.find("keyEpoch"), 1, max_safe_integer, out.identity.epoch) ||
			!number(value.find("serial"), expected_serial, expected_serial, out.serial) ||
			!number(value.find("proposalSerial"), 1, max_safe_integer, out.proposal))
			return {{}, "invalid_envelope"};
		out.identity.session_id = value.find("sessionId")->text;
		out.identity.set_id = value.find("setId")->text;
		out.identity.peer_session = static_cast<std::uint32_t>(peer);
		if (is(value.find("operation"), "stage"))
		{
			if (out.proposal != out.serial || !plain_text(value.find("address"), 1, 64) ||
				!number(value.find("port"), 1, 65535, port))
				return {{}, "invalid_candidate"};
			out.address = value.find("address")->text;
			out.port = static_cast<std::uint16_t>(port);
		}
		else
		{
			if (out.proposal >= out.serial || value.find("address") || value.find("port"))
				return {{}, "invalid_proposal"};
			if (is(value.find("operation"), "commit"))
				out.action = operation::commit;
			else if (is(value.find("operation"), "cancel"))
				out.action = operation::cancel;
			else
				return {{}, "invalid_operation"};
		}
		return {std::move(out), {}};
	}

	bool state::path_fault(std::uint64_t now) const
	{
		// An unheard peer may still be loading. After contact, path_quiet_us without input or with echoes acknowledging no
		// current-key send indicates a failed direction.
		const auto quiet = [now](std::uint64_t since)
		{
			return now >= since && now - since >= pbd::peer_endpoint::path_quiet_us;
		};
		return value.heard && (quiet(value.last_valid_us) || (unanswered() && quiet(std::max(value.first_sent_us, value.heard_us))));
	}

	bool state::proof_expired(std::uint64_t now) const
	{
		return now >= value.candidate_proof_us && now - value.candidate_proof_us > proof_lifetime_us;
	}

	bool state::unicast(const endpoint& target)
	{
		if (!target.port)
			return false;
		if (target.kind == pbd::peer_endpoint::family::v4)
			return target.address[0] != 0 && target.address[0] < 224;
		if (target.kind != pbd::peer_endpoint::family::v6 || target.address[0] == 0xff)
			return false;
		return std::any_of(target.address.begin(), target.address.end(), [](auto byte)
			{
				return byte != 0;
			});
	}

	void state::send_result(bool ok, std::uint32_t error)
	{
		std::lock_guard lock(mutex);
		value.socket.sent(ok, error);
	}

	void state::datagram(bool matches, std::uint64_t now)
	{
		std::lock_guard lock(mutex);
		value.socket.received(matches, now);
	}

	void state::rejected(pbd::peer_diagnostics::rejection reason)
	{
		std::lock_guard lock(mutex);
		value.socket.rejected(reason);
	}

	state::traffic_status state::traffic() const
	{
		std::lock_guard lock(mutex);
		return {value.enabled, value.recovering, value.identity.epoch, value.sequence, value.command_serial};
	}

	std::optional<state::traffic_status> state::try_traffic() const
	{
		std::unique_lock lock(mutex, std::try_to_lock);
		if (!lock)
			return {};
		return traffic_status{value.enabled, value.recovering, value.identity.epoch, value.sequence, value.command_serial};
	}

	bool state::matches(std::string_view session, std::string_view set, std::uint32_t peer, std::uint64_t epoch) const
	{
		std::lock_guard lock(mutex);
		return value.identity.session_id == session && value.identity.set_id == set && value.identity.peer_session == peer && value.identity.epoch == epoch;
	}

	void state::learned(const endpoint& target, std::uint64_t now)
	{
		std::lock_guard lock(mutex);
		value.active = target;
		value.sample_since_us = now;
		value.sample_arrival_us = value.sample_unix_ms = 0;
	}

	void state::sample_rtt(const endpoint& source, std::uint64_t epoch, std::uint64_t echo, std::uint64_t arrival,
		std::uint64_t unix_ms, std::uint64_t rtt)
	{
		std::unique_lock lock(mutex, std::try_to_lock);
		if (!lock || !value.enabled || value.identity.epoch != epoch || !value.sent || !value.heard ||
			value.active != source || value.recovering || value.proposal || !echo || !unix_ms ||
			echo < std::max(value.first_sent_us, value.sample_since_us) ||
			(value.previous_until_us && echo <= value.previous_until_us) || echo > arrival || rtt >= 2'000'000 ||
			arrival <= value.sample_arrival_us || unix_ms <= value.sample_unix_ms)
			return;
		value.sample_arrival_us = arrival;
		value.sample_unix_ms = unix_ms;
		value.sample_rtt_us = rtt;
	}

	void state::configure(context identity, endpoint active, std::uint64_t now, std::uint16_t local_port, std::uint16_t relay_local_port)
	{
		if (identity.session_id.size() > 64 || identity.set_id.size() > 64)
			identity = {};
		std::lock_guard lock(mutex);
		if (identity == value.identity)
		{
			if (value.active != active)
			{
				value.sample_since_us = now;
				value.sample_arrival_us = value.sample_unix_ms = 0;
			}
			value.active = active;
			value.local_port = local_port;
			value.relay_local_port = relay_local_port;
			return;
		}
		const auto serial = value.command_serial, sequence = value.sequence + 1;
		value = {};
		value.identity = std::move(identity);
		value.active = active;
		value.command_serial = serial;
		value.sequence = sequence;
		value.started_us = value.sample_since_us = now;
		value.local_port = local_port;
		value.relay_local_port = relay_local_port;
		value.enabled = value.identity.epoch && value.identity.peer_session && !value.identity.session_id.empty() && !value.identity.set_id.empty();
	}

	status state::get() const
	{
		// Allocate outside the lock shared with packet reception and sending.
		status copy;
		copy.identity.session_id.reserve(64);
		copy.identity.set_id.reserve(64);
		std::lock_guard lock(mutex);
		copy = value;
		return copy;
	}

	std::optional<status> state::try_get() const
	{
		status copy;
		copy.identity.session_id.reserve(64);
		copy.identity.set_id.reserve(64);
		std::unique_lock lock(mutex, std::try_to_lock);
		if (!lock)
			return {};
		copy = value;
		return copy;
	}

	void state::observe_progress(std::string_view session, std::string_view set, std::uint32_t peer, std::uint64_t epoch,
		std::optional<pbd::session_health::progress> progress)
	{
		std::lock_guard lock(mutex);
		if (!value.enabled || value.identity.session_id != session || value.identity.set_id != set ||
			value.identity.peer_session != peer || value.identity.epoch != epoch)
			return;
		if (progress && !pbd::session_health::valid(*progress))
			progress.reset();
		if (value.progress != progress)
		{
			value.progress = progress;
			++value.sequence;
		}
	}

	void state::received(std::uint64_t epoch, std::uint64_t now, std::optional<std::uint64_t> echo_us)
	{
		std::lock_guard lock(mutex);
		if (!value.enabled || value.identity.epoch != epoch)
			return;
		if (!value.heard)
		{
			value.heard = true;
			value.heard_us = now;
			++value.sequence;
		}
		value.last_valid_us = now;
		if (echo_us)
		{
			// Send times only grow, so an echo at or after the first send under this key is one of its sends. Once the peer
			// has received one, a reordered older echo does not undo it.
			value.echoed = true;
			value.answered = value.answered || (value.sent && *echo_us >= value.first_sent_us);
		}
		if (value.recovering && !unanswered())
		{
			value.paused_us += now - value.recovery_started_us;
			value.recovering = false;
			value.recovery_started_us = 0;
			++value.sequence;
		}
	}

	void state::sent(std::uint64_t epoch, std::uint64_t now)
	{
		std::lock_guard lock(mutex);
		if (!value.enabled || value.identity.epoch != epoch || value.sent)
			return;
		// Date the local input checks and echo checks without treating the unheard peer's loading time as loss.
		value.sent = true;
		value.first_sent_us = now;
		value.started_us = now;
		++value.sequence;
	}

	void state::poll(std::uint64_t now, bool idle)
	{
		std::lock_guard lock(mutex);
		if (!value.enabled)
			return;
		if (value.verified_proposal && proof_expired(now))
		{
			value.verified_proposal = 0;
			++value.sequence;
		}
		if (idle)
		{
			if (value.recovering)
			{
				value.paused_us += now - value.recovery_started_us;
				value.recovering = false;
				++value.sequence;
			}
			return;
		}
		if (!value.recovering && path_fault(now))
		{
			value.recovering = true;
			value.recovery_started_us = now;
			++value.request_id;
			++value.sequence;
		}
	}

	std::uint64_t state::paused(std::uint64_t now) const
	{
		std::lock_guard lock(mutex);
		return value.paused_us + (value.recovering && now >= value.recovery_started_us ? now - value.recovery_started_us : 0);
	}

	std::uint64_t state::wait_elapsed(std::uint64_t start, std::uint64_t now, std::uint64_t initial_credit) const
	{
		const auto total = paused(now);
		const auto credit = total >= initial_credit ? total - initial_credit : 0;
		return now >= start && now - start >= credit ? now - start - credit : 0;
	}

	bool state::expired(std::uint64_t now) const
	{
		std::lock_guard lock(mutex);
		return value.recovering && now >= value.recovery_started_us && now - value.recovery_started_us >= recovery_lease_us;
	}

	wait_result state::timeout(std::uint64_t start, std::uint64_t now, wait_limit limit, std::uint64_t initial_credit, bool watched_input) const
	{
		if (expired(now))
			return wait_result::recovery_exhausted;
		const auto heard = heard_at();
		// Loading can outlast a recovery. Neither late contact, resends nor time spent recovering
		// move the end of the load, even when the other game keeps sending the same boundary.
		if (limit.load_us && (heard || (watched_input && !traffic().enabled)))
			return now >= start && now - start >= limit.load_us ? wait_result::deadline : wait_result::pending;
		if (heard)
		{
			const auto from = std::max(start, *heard);
			return now >= from && now - from >= recovery_lease_us ? wait_result::recovery_exhausted : wait_result::pending;
		}
		return wait_elapsed(start, now, initial_credit) > limit.unheard_us ? wait_result::deadline : wait_result::pending;
	}

	std::optional<std::uint64_t> state::heard_at() const
	{
		std::lock_guard lock(mutex);
		if (!value.enabled || !value.heard)
			return {};
		return value.heard_us;
	}

	bool state::allows(const endpoint& source, std::uint64_t epoch, std::uint64_t now, std::uint64_t* proposal) const
	{
		std::lock_guard lock(mutex);
		const bool current = value.enabled && value.identity.epoch == epoch;
		const auto staged = current && value.proposal && source == value.candidate ? value.proposal : 0;
		if (proposal)
			*proposal = staged;
		return staged || (current && value.previous.kind != pbd::peer_endpoint::family::none && now <= value.previous_until_us && source == value.previous);
	}

	std::optional<endpoint> state::previous(std::uint64_t epoch, std::uint64_t now) const
	{
		std::lock_guard lock(mutex);
		if (value.enabled && value.identity.epoch == epoch && value.previous.kind != pbd::peer_endpoint::family::none &&
			now <= value.previous_until_us && value.previous != value.active && (!value.proposal || value.previous != value.candidate))
			return value.previous;
		return {};
	}

	std::optional<endpoint> state::probe(std::uint64_t epoch) const
	{
		std::lock_guard lock(mutex);
		if (value.enabled && value.identity.epoch == epoch && value.proposal && value.candidate != value.active)
			return value.candidate;
		return {};
	}

	bool state::prove(const endpoint& source, std::uint64_t epoch, std::uint64_t now)
	{
		std::lock_guard lock(mutex);
		if (!value.enabled || value.identity.epoch != epoch || !value.proposal || source != value.candidate || now < value.candidate_started_us)
			return false;
		value.candidate_proof_us = now;
		if (value.verified_proposal != value.proposal)
		{
			value.verified_proposal = value.proposal;
			++value.sequence;
		}
		return true;
	}

	void state::refuse(std::uint64_t serial, const char* reason)
	{
		std::lock_guard lock(mutex);
		if (serial != value.command_serial + 1)
			return;
		value.command_serial = serial;
		value.command_result = "refused";
		value.reason = reason;
		++value.sequence;
	}

	bool state::apply(const command& request, std::optional<endpoint> target, std::function<void(const endpoint&)> publish, std::uint64_t now)
	{
		std::lock_guard lock(mutex);
		if (request.serial != value.command_serial + 1)
			return false;
		value.command_serial = request.serial;
		++value.sequence;
		value.command_result = "refused";
		const auto deny = [&](const char* reason)
		{
			value.reason = reason;
			return false;
		};
		if (!value.enabled || request.identity != value.identity)
			return deny("stale_context");
		if (request.action == operation::stage)
		{
			if (value.proposal)
				return deny("candidate_pending");
			if (!target || !unicast(*target))
				return deny("invalid_endpoint");
			if (target->kind != value.active.kind)
				return deny("family_mismatch");
			value.candidate = *target;
			value.proposal = request.serial;
			value.verified_proposal = 0;
			value.candidate_started_us = now;
			value.sample_arrival_us = value.sample_unix_ms = 0;
		}
		else
		{
			if (!value.proposal || request.proposal != value.proposal)
				return deny("proposal_mismatch");
			if (request.action == operation::commit)
			{
				if (value.verified_proposal != value.proposal)
					return deny("candidate_unverified");
				if (proof_expired(now))
					return deny("candidate_stale");
				if (publish)
					publish(value.candidate);
				value.previous = value.active;
				value.previous_until_us = now + previous_path_us;
				value.active = value.candidate;
				value.active_proposal = value.proposal;
			}
			value.sample_since_us = now;
			value.sample_arrival_us = value.sample_unix_ms = 0;
			value.proposal = value.verified_proposal = 0;
			value.candidate = {};
		}
		value.command_result = "applied";
		value.reason = "";
		return true;
	}

	std::string status_json(const status& value, std::uint64_t now)
	{
		const auto last = value.last_valid_us ? value.last_valid_us : value.started_us;
		const auto sent_ago = value.sent && now >= value.first_sent_us ? (now - value.first_sent_us) / 1000 : 0;
		pbd::json::object_writer out;
		out.integer("keyEpoch", value.identity.epoch)
			.integer("peerSession", value.identity.peer_session)
			.integer("localPort", value.local_port)
			.integer("relayLocalPort", value.relay_local_port)
			.integer("family", static_cast<unsigned>(value.active.kind))
			.string("sessionId", value.identity.session_id)
			.string("setId", value.identity.set_id)
			.integer("requestId", value.request_id)
			.boolean("recovering", value.recovering)
			.boolean("sent", value.sent)
			.integer("sentAgoMs", sent_ago)
			.boolean("peerHeard", value.heard)
			.integer("lastValidReceiveAgoMs", now >= last ? (now - last) / 1000 : 0)
			.integer("commandSerial", value.command_serial)
			.string("commandResult", value.command_result)
			.integer("proposalSerial", value.proposal)
			.integer("verifiedProposalSerial", value.verified_proposal)
			.integer("activeProposalSerial", value.active_proposal)
			.string("reason", value.reason);
		// The round trip belongs to the active route, so it is left out while the route may change.
		if (value.sample_unix_ms && !value.recovering && !value.proposal)
			out.value("observedRtt", pbd::json::object_writer{}.integer("us", value.sample_rtt_us).integer("at", value.sample_unix_ms).text());
		return out.value("socket", pbd::peer_diagnostics::json(value.socket)).text();
	}
} // namespace pbd::peer_recovery
