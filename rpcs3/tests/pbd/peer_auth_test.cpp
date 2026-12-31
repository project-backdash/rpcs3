#include "pbd_test.h"
#include "peer_auth_fixture.h"

#include "Emu/PBD/core/match/pbd_lobby_set_model.h"
#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"
#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

using pbd::test::check;

namespace
{
	using pbd::test::shared_test_key;
	namespace auth = pbd::peer_auth;
	namespace message = pbd::peer_message;
	using bytes = std::vector<std::uint8_t>;
	constexpr std::uint32_t session = 0x1a2b3c4d;

	bytes from_hex(std::string_view hex)
	{
		bytes result;
		for (std::size_t i = 0; i < hex.size(); i += 2)
		{
			const auto digit = [](char c)
			{
				return c <= '9' ? c - '0' : c - 'a' + 10;
			};
			result.push_back(static_cast<std::uint8_t>((digit(hex[i]) << 4) | digit(hex[i + 1])));
		}
		return result;
	}

	bytes signed_end(std::uint64_t sequence = 0x0102030405060708)
	{
		const auto payload = message::encode_end({0, session, 7, 900});
		bytes result(auth::maximum_bytes);
		const auto size = auth::seal(shared_test_key(), sequence, payload, result);
		check(size != 0);
		result.resize(size);
		return result;
	}
} // namespace

PBD_TEST(PbdPeerAuth, BoundedSocketEvidenceDoesNotAdmitRejectedTraffic)
{
	using namespace pbd::peer_auth;
	using pbd::peer_diagnostics::rejection;
	key secret{};
	secret[0] = 17;
	state sender, receiver;
	check(sender.install(secret, 0) && receiver.install(secret, 1));
	std::array<std::uint8_t, maximum_bytes> packet{};
	pbd::peer_message::input_message input;
	input.role = 0;
	input.sync.session = 42;
	std::array<std::uint8_t, pbd::peer_message::max_input_bytes> payload{};
	const auto length = pbd::peer_message::encode_input(input, payload);
	const auto size = sender.send(std::span(payload).first(length), packet);
	rejection reason{};
	auto wire = std::span(packet).first(size);
	packet[size - 1] ^= 1;
	check(!receiver.receive(wire, &reason) && reason == rejection::tag);
	packet[size - 1] ^= 1;
	check(receiver.receive(wire, &reason).has_value() && reason == rejection::none);
	check(!receiver.receive(wire, &reason) && reason == rejection::replay);
	check(!receiver.receive(wire.first(3), &reason) && reason == rejection::format);
	receiver.retire();
	check(!receiver.receive(wire, &reason) && reason == rejection::epoch);
	check(pbd::peer_message::check_message_form(std::span(payload).first(length), 1, 42) == rejection::none);
	check(pbd::peer_message::check_message_form(std::span(payload).first(length), 0, 42) == rejection::role);
	check(pbd::peer_message::check_message_form(std::span(payload).first(length), 1, 43) == rejection::session);
	payload[pbd::peer_message::input_head::version] = pbd::peer_message::custom_input_version + 1;
	check(pbd::peer_message::check_message_form(std::span(payload).first(length), 1, 42) == rejection::version);
	pbd::peer_diagnostics::counters evidence;
	evidence.sent(false, 10051);
	evidence.sent(true, 0);
	evidence.received(false, 2000);
	evidence.received(true, 3000);
	evidence.rejected(rejection::tag);
	evidence.rejected(rejection::epoch);
	check(evidence.send_ok == 1 && evidence.send_failed == 1 && evidence.last_send_error == 10051);
	check(evidence.datagrams == 2 && evidence.source_match == 1 && evidence.source_mismatch == 1 && evidence.first_datagram_us == 2000);
	evidence.datagrams = std::numeric_limits<std::uint32_t>::max();
	evidence.received(true, 4000);
	check(evidence.datagrams == std::numeric_limits<std::uint32_t>::max());
	pbd::peer_recovery::state link;
	link.configure({"session", "set", 42, 1}, {}, 1000);
	link.datagram(false, 2000);
	link.rejected(rejection::tag);
	link.rejected(rejection::version);
	link.send_result(false, 10051);
	const auto status = link.get();
	check(!status.heard && !status.sent && !status.recovering && status.sequence == 1);
	const auto document = pbd::json::json_parser(pbd::peer_recovery::status_json(status, 3000)).parse();
	check(document.value && document.value->find("socket") && document.value->find("socket")->find("rejectTag")->text == "1" &&
		  document.value->find("socket")->find("rejectVersion")->text == "1");
	link.configure({"session", "next-set", 43, 2}, {}, 4000);
	check(link.get().socket.datagrams == 0 && link.get().socket.first_datagram_us == 0);
}

PBD_TEST(PbdPeerAuth, LostTerminalAnnouncementsCanDrainBeforeTheServiceResultAck)
{
	auth::state left, right;
	check(left.install(shared_test_key(), 0) && right.install(shared_test_key(), 1));
	const auto announce = [&](auth::state& sender, std::uint32_t role)
	{
		message::input_message value;
		value.role = role;
		value.confirmed = 899;
		value.sync.session = session;
		value.segment.number = value.digests.state_segment = 9;
		value.segment.first_index = 900;
		std::array<std::uint8_t, message::max_input_bytes> raw{};
		const auto size = message::encode_input(value, raw);
		bytes signed_bytes(auth::maximum_bytes);
		signed_bytes.resize(sender.send(std::span(raw).first(size), signed_bytes));
		return signed_bytes;
	};
	// Only the right-to-left terminal announcement gets through the first asymmetric burst.
	for (unsigned lost = 0; lost < 3; ++lost)
	{
		check(!announce(left, 0).empty());
		const auto inbound = announce(right, 1);
		check(left.receive(inbound));
	}
	using pbd::set_channel::command_kind;
	check(!pbd::lobby_set::terminal_results_acknowledged(true, true, command_kind::choice_rejected));
	check(left.can_learn() && right.can_learn());
	const auto retransmit = announce(left, 0);
	const auto received = right.receive(retransmit);
	check(received, "terminal completion must retain the key needed for a lost announcement's resend");
	message::input_message decoded;
	check(message::read_input(received->payload, 1, session, decoded) == message::input_check::valid);
	check(decoded.segment.number == 9 && decoded.segment.first_index == 900 && decoded.confirmed == 899);
	check(!right.receive(retransmit), "draining never permits an authenticated replay");
	check(!pbd::lobby_set::terminal_results_acknowledged(true, false, command_kind::show_post_set));
	check(pbd::lobby_set::terminal_results_acknowledged(true, true, command_kind::show_post_set));
	const auto epoch = left.epoch();
	left.retire();
	right.retire();
	check(left.epoch() != epoch && !right.receive(retransmit));
	auto next_key = shared_test_key();
	next_key[0] ^= 7;
	check(left.install(next_key, 0) && right.install(next_key, 1));
	check(!right.receive(retransmit));
	check(right.receive(announce(left, 0)), "the fresh next set must still exchange authenticated input");
}

PBD_TEST(PbdPeerAuth, MatchesRfc4231TruncatedSha256Vectors)
{
	// Public conformance inputs, never a live session key. https://www.rfc-editor.org/rfc/rfc4231#section-4.2
	bytes secret(20, 0x0b);
	const auto data = from_hex("4869205468657265");
	const auto digest = auth::authenticate(secret, data);
	check(digest);
	check(bytes(digest->begin(), digest->end()) == from_hex("b0344c61d8db38535ca8afceaf0bf12b"));
	const auto second = auth::authenticate(from_hex("4a656665"),
		from_hex("7768617420646f2079612077616e7420666f72206e6f7468696e673f"));
	check(second);
	check(bytes(second->begin(), second->end()) == from_hex("5bdcc146bf60754e6a042426089575c7"));
}

PBD_TEST(PbdPeerAuth, WritesAndReadsLiteralAuthenticatedEndBytes)
{
	// Header, sequence, payload length, production end codec, then the independent HMAC-SHA256/128 result.
	const auto golden = from_hex("5042442d4155544801000000080706050403020120000000"
								 "5042442d454e442101000000000000004d3c2b1a070000008403000000000000"
								 "694d6805a8081d9c5b1fbec185a0199d");
	check(signed_end() == golden);
	const auto opened = auth::open(shared_test_key(), golden);
	check(opened && opened->sequence == 0x0102030405060708);
	const auto end = message::read_end(opened->payload, 1, session);
	check(end && end->role == 0 && end->session == session && end->reason == 7 && end->tick == 900);
}

PBD_TEST(PbdPeerAuth, RefusesEveryTamperedByteWrongKeyAndLength)
{
	const auto golden = signed_end();
	for (std::size_t i = 0; i < golden.size(); ++i)
	{
		auto spoof = golden;
		spoof[i] ^= 1;
		check(!auth::open(shared_test_key(), spoof), "a changed header, game field or tag must refuse");
	}
	auto wrong_key = shared_test_key();
	wrong_key[0] ^= 1;
	check(!auth::open(wrong_key, golden));
	for (std::size_t size = 0; size < golden.size(); ++size)
		check(!auth::open(shared_test_key(), std::span(golden).first(size)));
	auto oversized = golden;
	oversized.push_back(0);
	check(!auth::open(shared_test_key(), oversized));
}

PBD_TEST(PbdPeerAuth, GatesOlderPeerInBothDirections)
{
	const auto raw = message::encode_end({0, session, 7, 900});
	check(!auth::open(shared_test_key(), raw));
	check(!message::read_end(signed_end(), 1, session));
	message::input_message input;
	check(message::read_input(signed_end(), 1, session, input) == message::input_check::bad_message);
}

PBD_TEST(PbdPeerAuth, RefusesInvalidWritesAndAcceptsMaximumPayload)
{
	bytes output(auth::maximum_bytes), payload(auth::maximum_payload_bytes, 0x42);
	check(auth::seal(shared_test_key(), 1, payload, output) == auth::maximum_bytes);
	check(auth::open(shared_test_key(), output));
	check(auth::seal(shared_test_key(), 0, payload, output) == 0);
	check(auth::seal(shared_test_key(), 1, {}, output) == 0);
	check(auth::seal(shared_test_key(), 1, payload, std::span(output).first(output.size() - 1)) == 0);
	payload.push_back(0);
	check(auth::seal(shared_test_key(), 1, payload, output) == 0);
}

PBD_TEST(PbdPeerAuth, RejectsReplaysButAllowsReorderingWithinTheWindow)
{
	auth::sequence_window window;
	check(!window.accept(0));
	check(window.accept(100));
	check(window.accept(98));
	check(!window.accept(98));
	check(!window.accept(100));
	check(window.accept(37));
	check(!window.accept(36));
	check(window.accept(164));
	check(!window.accept(100));
	check(window.accept(163));
	check(window.accept(std::numeric_limits<std::uint64_t>::max()));
	check(!window.accept(164));
	check(!window.accept(1));
	check(!window.accept(std::numeric_limits<std::uint64_t>::max()));
}

PBD_TEST(PbdPeerAuth, NoKeyPinsTheEndpointAndKeepsTheOlderWire)
{
	auth::state peer;
	check(!peer.can_learn());
	const auto raw = message::encode_end({0, session, 7, 900});
	std::array<std::uint8_t, auth::maximum_bytes> output;
	const auto size = peer.send(raw, output);
	check(size == raw.size() && std::equal(raw.begin(), raw.end(), output.begin()));
	const auto received = peer.receive(raw);
	check(received && received->epoch == 0 && peer.current(received->epoch));
	check(message::read_end(received->payload, 1, session));
}

PBD_TEST(PbdPeerAuth, SpoofCannotConsumeSequenceAndRetiredQueuedPacketsStayRetired)
{
	auth::state peer;
	check(peer.install(shared_test_key(), 1));
	check(peer.can_learn());
	const auto raw = message::encode_end({0, session, 7, 900});
	auth::state sender;
	check(sender.install(shared_test_key(), 0));
	bytes valid(auth::maximum_bytes);
	valid.resize(sender.send(raw, valid));
	auto spoof = valid;
	spoof.back() ^= 1;
	check(!peer.receive(spoof));
	const auto received = peer.receive(valid);
	check(received && message::read_end(received->payload, 1, session));
	check(!peer.receive(valid));
	check(!peer.install(shared_test_key(), 1), "reinstalling one key must not reset its replay window");
	check(!peer.receive(valid));
	auto rotated = shared_test_key();
	rotated[0] ^= 1;
	check(peer.install(rotated, 1));
	check(!peer.current(received->epoch));
	check(!peer.receive(valid));
	std::array<std::uint8_t, auth::maximum_bytes> output;
	const auto size = peer.send(raw, output);
	const auto outgoing_key = auth::direction_key(rotated, 1);
	check(outgoing_key);
	const auto opened = auth::open(*outgoing_key, std::span(output).first(size));
	check(opened && opened->sequence == 1);
}

PBD_TEST(PbdPeerAuth, ReflectionCannotConsumeAnInboundSequence)
{
	const auto left_key = auth::direction_key(shared_test_key(), 0), right_key = auth::direction_key(shared_test_key(), 1);
	check(left_key && right_key);
	check(bytes(left_key->begin(), left_key->end()) == from_hex("aa29577698a5b5e7b08e89b58f9d1f901698cb87a714a27d71eb5e6fcb7da0e8"));
	check(bytes(right_key->begin(), right_key->end()) == from_hex("3177e323497cf4d890249d52f6a64b7995950a29b3a2df7833b148eb01f378cd"));
	check(!auth::direction_key(shared_test_key(), 2));
	auth::state left, right;
	check(left.install(shared_test_key(), 0) && right.install(shared_test_key(), 1));
	const auto raw_left = message::encode_end({0, session, 7, 900});
	const auto raw_right = message::encode_end({1, session, 7, 900});
	bytes outbound(auth::maximum_bytes), inbound(auth::maximum_bytes);
	outbound.resize(left.send(raw_left, outbound));
	inbound.resize(right.send(raw_right, inbound));
	check(!left.receive(outbound));
	check(left.receive(inbound));
	check(!left.receive(inbound));
	check(right.receive(outbound));
}

PBD_TEST(PbdPeerAuth, RetirementDoesNotDowngradeAndFreshContinuationRestartsTheSequence)
{
	auth::state left, right;
	check(left.install(shared_test_key(), 0) && right.install(shared_test_key(), 1));
	const auto raw = message::encode_end({1, session, 7, 900});
	bytes old(auth::maximum_bytes);
	old.resize(right.send(raw, old));
	const auto admitted = left.receive(old);
	check(admitted);
	left.retire();
	check(left.retired() && !left.can_learn() && !left.current(admitted->epoch));
	check(!left.receive(old) && !left.receive(raw));
	bytes output(auth::maximum_bytes);
	check(left.send(raw, output) == 0);
	check(!left.install(shared_test_key(), 0));
	auto fresh = shared_test_key();
	fresh[0] ^= 1;
	check(left.install(fresh, 0) && right.install(fresh, 1));
	check(!left.retired() && left.can_learn() && !left.receive(old));
	output.resize(right.send(raw, output));
	check(auth::detail::load<std::uint64_t>(output, 12) == 1);
	const auto continued = left.receive(output);
	check(continued);
	check(!left.install(shared_test_key(), 0) && !right.install(shared_test_key(), 1),
		"a previously used key cannot restart either sequence after an intervening set");
	check(left.current(continued->epoch) && left.can_learn() && !left.receive(old));
	output.resize(auth::maximum_bytes);
	output.resize(right.send(raw, output));
	check(auth::detail::load<std::uint64_t>(output, 12) == 2);
	check(left.receive(output));
}

PBD_TEST(PbdPeerKeyPipe, WritesExactBoundedRequestAndRequiresThePrivateResponseVersion)
{
	namespace pipe = pbd::peer_key_pipe;
	pipe::nonce nonce{};
	nonce.fill(0x42);
	const auto request = pipe::request(0, session, "set-a", nonce);
	check(request);
	check(std::string_view(reinterpret_cast<const char*>(request->data()), 8) == "PBDKEY01");
	check(auth::detail::load<std::uint32_t>(*request, 8) == 1);
	check(auth::detail::load<std::uint32_t>(*request, 12) == 0);
	check(auth::detail::load<std::uint32_t>(*request, 16) == session);
	check(auth::detail::load<std::uint32_t>(*request, 20) == 5);
	check(std::equal(nonce.begin(), nonce.end(), request->begin() + 24));
	check(std::string_view(reinterpret_cast<const char*>(request->data() + 56), 5) == "set-a");
	check(std::all_of(request->begin() + 61, request->end(), [](auto c)
		{
			return c == 0;
		}));
	check(!pipe::request(2, session, "set-a", nonce));
	check(!pipe::request(0, session, "", nonce));
	check(!pipe::request(0, session, std::string(65, 'a'), nonce));
	check(!pipe::request(0, session, "bad id", nonce));
	pipe::response_bytes response{};
	std::copy(pipe::magic.begin(), pipe::magic.end(), response.begin());
	auth::detail::store(std::span(response), 8, std::uint32_t{1});
	auth::detail::store(std::span(response), 12, std::uint32_t{1});
	const auto secret = shared_test_key();
	std::copy(secret.begin(), secret.end(), response.begin() + 16);
	check(pipe::read_response(response) == secret);
	for (std::size_t length = 0; length < response.size(); ++length)
		check(!pipe::read_response(std::span(response).first(length)));
	for (const auto offset : {0u, 8u, 12u})
	{
		auto bad = response;
		bad[offset] ^= 1;
		check(!pipe::read_response(bad));
	}
}

PBD_TEST(PbdPeerKeyPipe, FailedAcknowledgementRetiresTheInstalledEpochWithoutDowngrading)
{
	for (const bool acknowledged : {false, true})
	{
		auth::state receiver, sender;
		check(receiver.install(shared_test_key(), 0) && sender.install(shared_test_key(), 1));
		const auto raw = message::encode_end({1, session, 7, 900});
		bytes packet(auth::maximum_bytes);
		packet.resize(sender.send(raw, packet));
		const auto queued = receiver.receive(packet);
		check(queued);
		check(pbd::peer_key_pipe::complete_install(receiver, acknowledged) == acknowledged);
		check(receiver.current(queued->epoch) == acknowledged);
		check(receiver.can_learn() == acknowledged && receiver.retired() == !acknowledged);
		packet.resize(auth::maximum_bytes);
		packet.resize(sender.send(raw, packet));
		check(receiver.receive(packet).has_value() == acknowledged);
		check(!receiver.receive(raw), "a failed private handoff cannot fall back to unauthenticated input");
		bytes output(auth::maximum_bytes);
		check((receiver.send(raw, output) != 0) == acknowledged);
	}
}
