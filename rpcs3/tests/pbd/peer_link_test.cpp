#ifdef _WIN32
#include <winsock2.h>
#endif

#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/emulator/peer/pbd_peer_receiver.h"
#include "Emu/PBD/core/peer/pbd_peer_auth.h"
#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"
#include "Emu/PBD/core/session/pbd_environment_names.h"
#include "Emu/PBD/platform/pbd_peer_endpoint.h"
#include "Emu/PBD/platform/pbd_socket.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;

namespace
{
	// Opens the link towards `address` and names the refusal; empty when the link opened.
	std::string open_link(peer_match_fixture& session, std::string_view address)
	{
		auto& link = session.match().peer.link;
		struct opened
		{
			session_runtime::peer_state::link_state& link;
			~opened()
			{
				link.release_transport();
			}
		} closes{link};
		link.address.fill(0);
		std::copy(address.begin(), address.end(), link.address.begin());
		link.remote_port = 49152;
		try
		{
			session_runtime::open_peer_socket(session.engine().configuration, session.match().peer.link);
		}
		catch (const session_runtime::session_error& error)
		{
			return error.message;
		}
		return {};
	}

	// Whether the match may go on towards another PC. Asked without opening a socket on every interface.
	bool accepts_another_pc(peer_match_fixture& session)
	{
		try
		{
			session_runtime::require_peer_key(
				session.engine().configuration, session.match().peer.link, peer_endpoint::make_v4(0x070200c0, 0x00c0)); // 192.0.2.7:49152
		}
		catch (const session_runtime::session_error&)
		{
			return false;
		}
		return true;
	}
} // namespace

PBD_TEST(PbdPeerLink, ASetAgainstAnotherPcNeedsItsKey)
{
	const auto start = [](std::string_view policy, std::string_view channel)
	{
		return configuration::environment(configuration::names, [=](std::string_view key) -> const char*
			{
				return key == "PBD_SESSION_POLICY" ? policy.data() : key == "PBD_SET_CHANNEL" ? channel.data() :
			                                                                                    nullptr;
			});
	};
	// A lobby set, a friend room joined by its code, which has no set channel, and a diagnostic build's scripted pair, which
	// names no policy.
	for (const auto& [policy, channel] : {std::pair{"direct-v1", "set"}, std::pair{"direct-v1", ""}, std::pair{"", ""}})
	{
		lobby_test_state::sample_document test;
		const auto environment = start(policy, channel);
		peer_match_fixture session(test.directory, environment);
		using peer_endpoint::route;
		auto& link = session.match().peer.link;
		link.route = route::direct;
		check(open_link(session, "127.0.0.1").empty(), "two games on one PC play without a key");
		for (const auto stated : {route::direct, route::relay, route::unstated})
		{
			link.route = stated;
			check(open_link(session, "192.0.2.7") == "peer_auth_key_missing", "a match against another PC started without its key");
			check(stated == route::direct || open_link(session, "127.0.0.1") == "peer_auth_key_missing", "the relay's port on this PC leads to another one");
		}
		peer_auth::key secret{};
		secret[0] = 17;
		check(link.auth.install(secret, 0) && open_link(session, "127.0.0.1").empty() && accepts_another_pc(session), "a match with its key was refused");
	}
}

// A hidden preparation run states no route: its launcher gives it a port of this PC that nobody answers.
PBD_TEST(PbdPeerLink, APreparationRunNeedsNoKey)
{
	constexpr std::string_view keys[]{"PBD_QUIET_WINDOW"};
	const configuration::environment settings(keys, [](std::string_view)
		{
			return "1";
		});
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory, settings);
	auto& link = session.match().peer.link;
	check(open_link(session, "127.0.0.1").empty(), "a preparation run was refused");
	check(open_link(session, "192.0.2.7") == "peer_auth_key_missing");
	link.route = peer_endpoint::route::relay;
	check(open_link(session, "127.0.0.1") == "peer_auth_key_missing");
}

// A long queue is worked off by several polls, in the order of its arrival and without a loss.
PBD_TEST(PbdPeerLink, ALongQueueTakesSeveralPolls)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	engine.rows.inputs.resize(512);
	engine.rows.extend(session.playback().match_replay.requested);
	constexpr u32 queued = 300;
	for (u32 tick = 0; tick < queued; ++tick)
	{
		peer_message::input_message m;
		m.count = 1;
		m.inputs[0] = {tick, 0x0010};
		session.queue_message(m, 0);
	}
	check(session.poll(0) && !peer.rx.queue.empty() && peer.link.received >= 100, "one poll took the whole queue");
	check(peer.link.received + peer.rx.queue.size() == queued && static_cast<u64>(peer.confirmation.remote_newest) + 1 == peer.link.received);
	check(session.poll(0) && peer.rx.queue.empty() && peer.link.received == queued);
}

// The receive thread fills the queue and counts while the game's thread polls, sends its state and reads the counts.
PBD_TEST(PbdPeerLink, PacketsArriveWhileTheGamePolls)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	engine.rows.inputs.resize(512);
	engine.rows.extend(session.playback().match_replay.requested);
	peer_auth::key secret{};
	secret[0] = 17;
	peer_auth::state sender;
	check(peer.link.auth.install(secret, peer.role) && sender.install(secret, 1 - peer.role));

	check(socket::startup());
	struct loopback
	{
		socket::handle game = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP), other = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		sockaddr_in game_at = bind_to_any_port(game), other_at = bind_to_any_port(other);

		static sockaddr_in bind_to_any_port(socket::handle value)
		{
			sockaddr_in at{};
			at.sin_family = AF_INET;
			at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			socket::address_length length = sizeof(at);
			check(::bind(value, reinterpret_cast<const sockaddr*>(&at), length) == 0 && socket::nonblocking(value));
			check(::getsockname(value, reinterpret_cast<sockaddr*>(&at), &length) == 0);
			return at;
		}
		~loopback()
		{
			socket::close(game);
			socket::close(other);
			socket::cleanup();
		}
	} sockets;
	peer.link.target.store(peer_endpoint::make_v4(sockets.other_at.sin_addr.s_addr, sockets.other_at.sin_port));

	struct receiving
	{
		peer_state::rx_state& rx;
		~receiving()
		{
			rx.stop.store(true);
			rx.thread.join();
		}
	} stops{peer.rx};
	peer.rx.thread = std::thread([&]
		{
			peer_receiver{peer.link, peer.rx, peer.role, peer.session, test.directory, sockets.game, true}.run();
		});

	// Linux drops what a socket's buffer cannot hold, here after 222 datagrams, so only a few wait to be read at a time.
	constexpr u32 messages = 300, most_waiting = 64;
	const auto until = session_clock::now() + std::chrono::seconds(20);
	std::array<u8, peer_message::max_input_bytes> payload;
	std::array<u8, peer_auth::maximum_bytes> packet;
	for (u32 tick = 0; tick < messages; ++tick)
	{
		peer_message::input_message m;
		m.role = 1 - peer.role;
		m.sync.session = peer.session;
		m.count = 1;
		m.inputs[0] = {tick, 0x0010};
		const auto size = sender.send(std::span(payload).first(peer_message::encode_input(m, payload)), packet);
		check(::sendto(sockets.other, reinterpret_cast<const char*>(packet.data()), static_cast<int>(size), 0,
				  reinterpret_cast<const sockaddr*>(&sockets.game_at), sizeof(sockets.game_at)) == static_cast<int>(size));
		do
			check(session.poll(0));
		while (tick + 1 - peer.link.received >= most_waiting && session_clock::now() < until);
	}
	while (peer.link.received < messages && session_clock::now() < until)
		check(session.poll(0));
	check(peer.link.received == messages && peer.confirmation.remote_newest == static_cast<s32>(messages) - 1);
	check(peer.link.recovery.get().socket.datagrams == messages && peer.link.watched_valid_us.load() != 0);
}

// Numbers 1 and 9 share a slot of the announcements, so the setup digest may look new again.
PBD_TEST(PbdPeerLink, ASetupDigestHasOneRow)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	const auto records = test.directory / "peer-transport.jsonl";
	check(peer.file.open(env::to_utf8(records)));
	for (const u32 number : {1u, 1u, 9u, 1u})
	{
		peer_message::input_message m;
		m.digests.state_segment = number;
		m.digests.state = 100 + number;
		session.queue_message(m, 1);
	}
	check(session.poll(1) && peer.file.drain());
	std::ifstream file(records, std::ios::binary);
	const std::string rows{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	constexpr std::string_view row = R"({"type":"peer_setup_digest","digest":101})";
	const auto first = rows.find(row);
	check(first != std::string::npos && rows.find("peer_setup_digest", first + row.size()) == std::string::npos, "the setup digest has no row of its own");
}

namespace
{
	// One message of the other PC that came from `source`.
	void hear_from(peer_match_fixture& session, const peer_endpoint::endpoint& source, u64 arrival_us)
	{
		auto& queue = session.match().peer.rx.queue;
		session.queue_message({}, 1);
		queue.back().source = source;
		queue.back().arrival_us = arrival_us;
		check(session.poll(1) && queue.empty(), "a message of the other PC ended the set");
	}
} // namespace

// The launcher stages another path in mid set and commits it later. What comes by it, or by the path left behind, says
// nothing of the current address: that one moves when it is silent and stays while it is heard.
PBD_TEST(PbdPeerLink, OnlyItsOwnMessagesHoldTheTarget)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& match = session.match();
	auto& link = match.peer.link;
	const auto address = [](const char* host, u16 port)
	{
		const auto parsed = peer_transport::address(host, port);
		check(parsed.has_value());
		return *parsed;
	};
	const auto first = address("192.0.2.7", 47001), second = address("192.0.2.7", 47002), third = address("192.0.2.7", 47003);
	const auto staged = address("198.51.100.9", 47001);
	peer_auth::key secret{};
	secret[0] = 17;
	check(link.auth.install(secret, 0));
	link.learn_endpoint = true;
	link.target.store(first);
	match.peer.session = 42;
	const auto written = std::make_shared<std::atomic<u64>>(0); // the newest path command that the launcher wrote
	link.path_reader = std::make_unique<numbered_files::background_reader>([written](u64 serial) -> json::result<std::string>
		{
			if (serial > written->load())
				return {{}, "unavailable"};
			const std::string head = R"({"schema":"pbd-network-path-1","sessionId":"session-test","setId":"set-test","peerSession":42,"keyEpoch":1,)";
			return {head + (serial == 1 ? R"("serial":1,"operation":"stage","proposalSerial":1,"address":"198.51.100.9","port":47001})" :
										  R"("serial":2,"operation":"commit","proposalSerial":1})"),
				{}};
		});
	const auto command = [&](u64 serial)
	{
		written->store(serial);
		const auto until = session_clock::now() + std::chrono::seconds(2);
		while (link.recovery.traffic().command_serial < serial && session_clock::now() < until)
		{
			check(session.poll(1));
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		check(std::string_view(link.recovery.get().command_result) == "applied", "a path command was refused");
	};
	const u64 start = session_us() - 2'000'000;
	command(1);
	hear_from(session, staged, start);
	check(link.target.load() == first && !link.target_confirmed.load(), "the staged path vouched for an address that was never heard");
	hear_from(session, second, start + 1);
	check(link.target.load() == second && link.target_confirmed.load());
	for (u64 since = 100'000; since <= 600'000; since += 100'000)
		hear_from(session, staged, start + since);
	hear_from(session, third, start + 610'000);
	check(link.target.load() == third, "the staged path vouched for an address that fell silent");
	// Heard again and again, once late: nothing takes its place, and what comes from elsewhere is dropped.
	for (const u64 since : {700'000u, 800'000u, 800'000u, 1'200'000u})
		hear_from(session, third, start + since);
	hear_from(session, first, start + 1'300'000);
	check(link.target.load() == third && link.dropped_foreign == 1);
	hear_from(session, staged, session_us());
	command(2);
	hear_from(session, third, session_us());
	hear_from(session, second, session_us());
	check(link.target.load() == staged && link.dropped_foreign == 2, "the committed path was left at once");
	hear_from(session, staged, session_us());
	check(link.target.load() == staged && link.endpoint_changes == 3);
}

#ifdef _WIN32
// Datagrams that never stop arriving leave the receiver's own watches their turn.
PBD_TEST(PbdPeerLink, AFloodedPortStillReturnsToTheWatches)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& match = session.match();
	WSADATA wsa{};
	check(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
	struct loopback
	{
		SOCKET sender = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP), receiver = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		~loopback()
		{
			::closesocket(sender);
			::closesocket(receiver);
			::WSACleanup();
		}
	} sockets;
	sockaddr_in bound{};
	bound.sin_family = AF_INET;
	bound.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int bound_len = static_cast<int>(sizeof(bound));
	const int room = 1 << 20;
	check(::setsockopt(sockets.receiver, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof(room)) == 0);
	check(::bind(sockets.receiver, reinterpret_cast<const sockaddr*>(&bound), bound_len) == 0 && socket::nonblocking(sockets.receiver));
	check(::getsockname(sockets.receiver, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0);
	constexpr u32 pass = session_runtime::peer_receiver::datagrams_per_pass;
	for (u32 count = 0; count < 2 * pass; ++count)
		check(::sendto(sockets.sender, "x", 1, 0, reinterpret_cast<const sockaddr*>(&bound), bound_len) == 1);
	session_runtime::peer_receiver receiver{match.peer.link, match.peer.rx, match.peer.role, match.peer.session, test.directory, sockets.receiver, true};
	receiver.receive_available(sockets.receiver);
	check(match.peer.link.recovery.get().socket.datagrams == pass, "one pass read every datagram there was");
	receiver.receive_available(sockets.receiver);
	receiver.receive_available(sockets.receiver);
	check(match.peer.link.recovery.get().socket.datagrams == 2 * pass);
}
#endif
