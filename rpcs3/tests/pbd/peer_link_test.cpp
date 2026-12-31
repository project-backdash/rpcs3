#ifdef _WIN32
#include <winsock2.h>
#endif

#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/session/pbd_segment_agreement.h"
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/emulator/peer/pbd_peer_receiver.h"
#include "Emu/PBD/core/peer/pbd_peer_auth.h"
#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"
#include "Emu/PBD/core/session/pbd_environment_names.h"
#include "Emu/PBD/core/session/pbd_session_health.h"
#include "Emu/PBD/platform/pbd_peer_endpoint.h"
#include "Emu/PBD/platform/pbd_socket.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>
#include <new>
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

PBD_TEST(PbdPeerLink, FailedQueueGrowthDropsOnlyThatDatagram)
{
	peer_state::rx_state incoming;
	rx_packet packet;
	packet.arrival_us = 7;
	const auto push = [&]
	{
		incoming.queue.push_back(packet);
	};
	peer_receiver::enqueue(incoming, push);
	peer_receiver::enqueue(incoming, []
		{
			throw std::bad_alloc{};
		});
	packet.arrival_us = 9;
	peer_receiver::enqueue(incoming, push);
	check(incoming.overflow.load() == 1 && incoming.queue.size() == 2);
	check(incoming.queue.front().arrival_us == 7 && incoming.queue.back().arrival_us == 9);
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

namespace
{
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
	};
} // namespace

PBD_TEST(PbdPeerLink, AsymmetricTerminalLossDrainsBothResultsBeforeKeyRetirement)
{
	using namespace lobby_test_state;
	const pbd::test::restore_volume volume;
	check(socket::startup());
	loopback sockets;
	sample_document first, second;
	peer_match_fixture left(first.directory), right(second.directory);
	peer_auth::key secret{};
	secret.fill(0x42);
	right.match().peer.role = 1;
	for (auto* game : {&left, &right})
	{
		auto& engine = game->engine();
		auto& peer = game->match().peer;
		peer.session = 123;
		check(peer.link.auth.install(secret, peer.role));
		engine.rows.inputs.resize(32);
		engine.rows.extend(false);
		engine.rows.peer_remote_arrival.fill(-1);
		engine.next_index = 11;
		auto& segments = engine.session.segments;
		segments.number = 9;
		segments.index = 11;
		segments.prev_scene = supported_game::scene::round_play;
		segments.scene = supported_game::scene::mode_init;
		check(game->match().lobby.set->begin(0, 0x8000007b, {123, 7, std::string(64, 'b'), "NPUB30009", true}));
	}
	auto& sender = left.match().peer.link;
	auto& peer = right.match().peer;
	sender.socket_handle = static_cast<u64>(sockets.game);
	sender.target.store(peer_endpoint::make_v4(sockets.other_at.sin_addr.s_addr, sockets.other_at.sin_port));
	peer.link.target.store(peer_endpoint::make_v4(sockets.game_at.sin_addr.s_addr, sockets.game_at.sin_port));
	auto menu = left.make_boundary();
	auto lagging = right.make_boundary();
	left.engine().rows.claim_sample(10).entry_seen = true;
	left.engine().rows.inputs[10].p1 = 0x40;
	peer.prediction.use_arrived = true;
	peer.confirmation.scan_from = 10;
	right.engine().rows.claim_sample(10).raw[0] = 0x40;

	// The final send is lost. Both games saw three rounds, but only the first has agreed on the exit.
	menu.peer().send(10);
	check(socket::readable(sockets.other, socket::invalid).direct);
	std::array<char, peer_auth::maximum_bytes> dropped;
	check(peer_transport::receive(sockets.other, dropped).size > 0);
	win_game(*left.match().lobby.set);
	auto& driver = *right.match().lobby.set;
	win_rounds(driver);
	check(publish_rows(driver, 11));
	const auto exit_game = [&]
	{
		const auto start = lagging.segments().peer_segment_ready(9, 11);
		if (!start)
			return false;
		check(*start == 11 && lagging.readiness().remote_word(10, 11) == 0x40);
		check(add_observation(driver, *start, phase::match_end, 3, 0, winner::left));
		lagging.confirmed().publish_lobby_through(*start);
		return driver.complete();
	};
	check(!exit_game() && !peer.fault && !driver.complete() && right.match().lobby.channel->last_event() < 3);

	// A pending leave ends the menu after its first keep-peer pass, without a timed wait.
	left.engine().game_overlay.enabled = true;
	left.engine().session.pending_end = user_stopped;
	check(menu.hold_game_overlay(11) && left.engine().reason.load() == user_stopped);
	sender.socket_handle = ~u64{0};
	check(sender.terminal_idle(sender.auth.epoch()) && !sender.auth.retired());
	check(socket::readable(sockets.other, socket::invalid).direct);
	peer_receiver receiver{peer.link, peer.rx, peer.role, peer.session, second.directory, sockets.other, true};
	receiver.receive_available(sockets.other);
	check(right.poll(10) && exit_game());
	for (auto* files : {&first, &second})
	{
		check(is(files->read(3).find("type"), "game_result"));
		check(is(files->read(4).find("type"), "set_ended"));
	}
	for (auto* game : {&left, &right})
	{
		check(!game->match().peer.link.auth.retired());
		command agreed;
		agreed.serial = 1;
		agreed.kind = command_kind::show_post_set;
		game->make_boundary().lobby().menu_command(agreed);
		check(game->match().peer.link.auth.retired());
	}
}

PBD_TEST(PbdPeerLink, OnlyTheFinishedKeyIgnoresAnEndWhileTheOwnerAcknowledgesTheNextSet)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	auto& link = peer.link;
	check(socket::startup());
	loopback sockets;
	link.target.store(peer_endpoint::make_v4(sockets.other_at.sin_addr.s_addr, sockets.other_at.sin_port));
	peer_receiver receiver{link, peer.rx, peer.role, peer.session, test.directory, sockets.game, true};
	peer_auth::key secret{};
	peer_auth::state sender;
	for (const u32 tick : {41u, 42u})
	{
		++secret[0];
		check(link.auth.install(secret, peer.role) && sender.install(secret, 1 - peer.role));
		if (tick == 41)
			link.terminal_epoch.store(link.auth.epoch());
		const auto end = peer_message::encode_end({1 - peer.role, peer.session, session_runtime::user_stopped, tick});
		std::array<u8, peer_auth::maximum_bytes> packet;
		const auto size = sender.send(end, packet);
		check(size && ::sendto(sockets.other, reinterpret_cast<const char*>(packet.data()), static_cast<int>(size), 0,
						  reinterpret_cast<const sockaddr*>(&sockets.game_at), sizeof(sockets.game_at)) == static_cast<int>(size));
		check(socket::readable(sockets.game, socket::invalid).direct);
		receiver.receive_available(sockets.game);
		check(link.stop_noticed.load() == (tick == 42));
	}
	std::ifstream record(test.directory / "session-peer-stop.json");
	const std::string text{std::istreambuf_iterator<char>(record), {}};
	check(text.find("\"remote_tick\":42") != std::string::npos);
}

// The receive thread fills the queue and counts while the game's thread polls, sends its state and reads the counts.
// A game that stands still in a fight must not look like a lost connection: its receive thread goes on answering.
PBD_TEST(PbdPeerLink, AGameThatStandsStillInAFightIsStillHeard)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	auto& link = peer.link;
	check(socket::startup());
	loopback sockets;
	link.socket_handle = static_cast<u64>(sockets.game);
	link.target.store(peer_endpoint::make_v4(sockets.other_at.sin_addr.s_addr, sockets.other_at.sin_port));
	peer_auth::key secret{};
	secret[0] = 17;
	peer_auth::state other_pc;
	check(link.auth.install(secret, peer.role) && other_pc.install(secret, 1 - peer.role));
	peer_receiver receiver{link, peer.rx, peer.role, peer.session, test.directory, sockets.game, true};
	receiver.key_epoch = link.auth.epoch();

	peer_message::input_message m;
	m.role = peer.role;
	m.sync.session = peer.session;
	m.sync.boundary = 61;
	m.sync.echo_us = 7;
	std::array<u8, peer_message::max_input_bytes> message;
	const auto size = peer_message::encode_input(m, message);
	const auto heard = [&]() -> std::optional<peer_message::input_message>
	{
		if (!socket::readable(sockets.other, socket::invalid).direct)
			return {};
		std::array<char, peer_auth::maximum_bytes> packet;
		const auto got = peer_transport::receive(sockets.other, packet);
		const auto opened = other_pc.receive(std::span(reinterpret_cast<const u8*>(packet.data()), static_cast<usz>(got.size)));
		peer_message::input_message read;
		check(opened && peer_message::read_input(opened->payload, 1 - peer.role, peer.session, read) == peer_message::input_check::valid);
		return read;
	};

	constexpr u64 at = 1'000'000, still = peer_receiver::still_after_us;
	link.last_input.keep(std::span(message).first(size), link.auth.epoch(), at);
	receiver.answer_for_a_still_game(at + still - 1);
	check(!heard(), "a slow frame was answered for");
	receiver.answer_for_a_still_game(at + still);
	receiver.answer_for_a_still_game(at + still + 1);
	const auto first = heard();
	check(first && first->sync.boundary == 61 && first->sync.send_us == at + still && !first->sync.echo_us);
	check(!heard(), "the same moment was answered for twice");
	receiver.answer_for_a_still_game(at + still + peer_receiver::answer_every_us);
	check(heard().has_value(), "the game that still stands was given up");

	// Loading, or an end that is already known, stays silent.
	link.last_input.keep({}, link.auth.epoch(), at);
	receiver.answer_for_a_still_game(at + 9 * still);
	link.last_input.keep(std::span(message).first(size), link.auth.epoch(), at);
	link.stop_noticed.store(true);
	receiver.answer_for_a_still_game(at + 9 * still);
	check(!heard());
	link.socket_handle = ~u64{0};
}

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
	loopback sockets;
	peer.link.target.store(peer_endpoint::make_v4(sockets.other_at.sin_addr.s_addr, sockets.other_at.sin_port));

	peer_receiver receiver{peer.link, peer.rx, peer.role, peer.session, test.directory, sockets.game, true};
	struct receiving
	{
		peer_state::rx_state& rx;
		~receiving()
		{
			rx.stop.store(true);
			if (rx.thread.joinable())
				rx.thread.join();
		}
	} stops{peer.rx};

	// Linux drops what a socket's buffer cannot hold, here after 222 datagrams, so only a few wait to be read at a time.
	constexpr u32 messages = 300, most_waiting = 64;
	const auto until = session_clock::now() + std::chrono::seconds(20);
	std::array<u8, peer_message::max_input_bytes> payload;
	std::array<u8, peer_auth::maximum_bytes> packet;
	for (u32 tick = 0; tick < messages; ++tick)
	{
		if (tick == 1)
		{
			secret[0]++;
			check(peer.link.auth.install(secret, peer.role) && sender.install(secret, 1 - peer.role));
		}
		peer_message::input_message m;
		m.role = 1 - peer.role;
		m.sync.session = peer.session;
		m.count = 1;
		m.inputs[0] = {tick, 0x0010};
		const auto size = sender.send(std::span(payload).first(peer_message::encode_input(m, payload)), packet);
		check(::sendto(sockets.other, reinterpret_cast<const char*>(packet.data()), static_cast<int>(size), 0,
				  reinterpret_cast<const sockaddr*>(&sockets.game_at), sizeof(sockets.game_at)) == static_cast<int>(size));
		if (!tick)
		{
			// The first authenticated packet is already readable when the receiver resumes at expiry.
			receiver.key_epoch = peer.link.auth.epoch();
			peer.link.heard(1);
			check(pbd::socket::readable(sockets.game, pbd::socket::invalid).direct);
			receiver.poll_once(1 + session_health::receiver_silence_us);
			check(!peer.link.stop_noticed.load() && receiver.watched() > 1 && peer.rx.queue.size() == 1);
		}
		else if (tick == 1)
		{
			// The key changed after the start of the pass but before service of this socket.
			check(pbd::socket::readable(sockets.game, pbd::socket::invalid).direct);
			receiver.receive_available(sockets.game);
			check(receiver.key_epoch == peer.link.auth.epoch() && receiver.watched() && peer.rx.queue.size() == 1);
			peer.rx.thread = std::thread([&]
				{
					receiver.run();
				});
		}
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

PBD_TEST(PbdPeerLink, AQueuedProbeFromACancelledRouteCannotActOnTheSet)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	auto& link = peer.link;
	peer_auth::key secret{};
	secret[0] = 17;
	check(link.auth.install(secret, 0));
	peer.session = 42;
	const peer_endpoint::endpoint direct{peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234};
	const peer_endpoint::endpoint relay{peer_endpoint::family::v4, {127, 0, 0, 1}, 0x2345};
	link.target.store(direct);
	const peer_recovery::context identity{"session", "set", 42, link.auth.epoch()};
	link.recovery.configure(identity, direct, 1000);
	hear_from(session, direct, 1000);
	check(link.recovery.apply({identity, 1, peer_recovery::operation::stage, 1}, relay));
	peer_message::input_message probe;
	probe.count = 1;
	probe.inputs[0] = {0, 0x10};
	session.queue_message(probe, 1);
	peer.rx.queue.back().source = relay;
	check(link.recovery.apply({identity, 2, peer_recovery::operation::cancel, 1}) && session.poll(1));
	check(link.target.load() == direct && link.dropped_foreign == 1);
	check(session.engine().rows.peer_remote_arrival[0] < 0 && !peer.fault);
}

PBD_TEST(PbdPeerLink, ACancelledDirectProbeCannotMoveASilentTarget)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	auto& link = peer.link;
	peer_auth::key secret{};
	secret[0] = 17;
	check(link.auth.install(secret, 0));
	peer.session = 42;
	const peer_endpoint::endpoint first{peer_endpoint::family::v4, {192, 0, 2, 7}, 0x1234};
	const peer_endpoint::endpoint second{peer_endpoint::family::v4, {198, 51, 100, 9}, 0x2345};
	link.target.store(first);
	const peer_recovery::context identity{"session", "set", 42, link.auth.epoch()};
	link.recovery.configure(identity, first, 1'000'000);
	hear_from(session, first, 1'000'000);
	check(link.recovery.apply({identity, 1, peer_recovery::operation::stage, 1}, second, {}, 1'100'000));
	peer_message::input_message probe;
	probe.count = 1;
	probe.inputs[0] = {0, 0x10};
	session.queue_message(probe, 1);
	auto& packet = peer.rx.queue.back();
	packet.source = second;
	packet.arrival_us = 1'600'000;
	check(packet.by_path(link.recovery) && packet.proposal == 1);
	check(link.recovery.apply({identity, 2, peer_recovery::operation::cancel, 1}, {}, {}, 1'605'000));
	hear_from(session, first, 1'610'000);
	check(link.target.load() == first && link.target_heard_us == 1'610'000 && link.dropped_foreign == 1);
	check(session.engine().rows.peer_remote_arrival[0] < 0 && !peer.fault);
	hear_from(session, second, 2'210'000);
	check(link.target.load() == second && link.endpoint_changes == 1);
}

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
// The exact-batch checks provide two full passes. Each read must wait for its own datagram,
// even if the loopback stack has delivered only a prefix when the receiver wakes.
static void expect_batches(SOCKET socket)
{
	u_long nonblocking = 0;
	const DWORD timeout = 2000;
	check(::ioctlsocket(socket, FIONBIO, &nonblocking) == 0);
	check(::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == 0);
	WSAPOLLFD input{socket, POLLRDNORM, 0};
	check(::WSAPoll(&input, 1, timeout) == 1 && (input.revents & POLLRDNORM));
}

PBD_TEST(PbdPeerLink, ExpiryChecksTheNextBatchButRejectedTrafficCannotKeepTheSetAlive)
{
	for (const bool valid : {true, false})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& peer = session.match().peer;
		check(socket::startup());
		loopback sockets;
		const int room = 1 << 20;
		check(::setsockopt(sockets.game, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof(room)) == 0);
		peer.link.target.store(peer_endpoint::make_v4(sockets.other_at.sin_addr.s_addr, sockets.other_at.sin_port));
		peer_receiver receiver{peer.link, peer.rx, peer.role, peer.session, test.directory, sockets.game, true};
		peer_auth::key secret{};
		secret[0] = 17;
		peer_auth::state sender;
		check(peer.link.auth.install(secret, peer.role) && sender.install(secret, 1 - peer.role));
		receiver.key_epoch = peer.link.auth.epoch();
		peer.link.heard(1);
		constexpr u32 pass = peer_receiver::datagrams_per_pass;
		const auto send_packet = [&](const char* bytes, int size)
		{
			check(::sendto(sockets.other, bytes, size, 0, reinterpret_cast<const sockaddr*>(&sockets.game_at), sizeof(sockets.game_at)) == size);
		};
		for (u32 count = 0; count < (valid ? 2 * pass - 1 : 2 * pass + 1); ++count)
			send_packet("x", 1);
		if (valid)
		{
			peer_message::input_message m;
			m.role = 1 - peer.role;
			m.sync.session = peer.session;
			m.count = 1;
			m.inputs[0] = {1, 0x0010};
			std::array<u8, peer_message::max_input_bytes> payload;
			std::array<u8, peer_auth::maximum_bytes> packet;
			const auto size = sender.send(std::span(payload).first(peer_message::encode_input(m, payload)), packet);
			send_packet(reinterpret_cast<const char*>(packet.data()), static_cast<int>(size));
		}
		expect_batches(sockets.game);
		receiver.poll_once(1 + session_health::receiver_silence_us);
		check(peer.link.stop_noticed.load() == !valid);
		check(peer.rx.queue.size() == (valid ? 1u : 0u));
		check(peer.link.recovery.get().socket.datagrams == 2 * pass);
	}
}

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
	expect_batches(sockets.receiver);
	session_runtime::peer_receiver receiver{match.peer.link, match.peer.rx, match.peer.role, match.peer.session, test.directory, sockets.receiver, true};
	receiver.receive_available(sockets.receiver);
	check(match.peer.link.recovery.get().socket.datagrams == pass, "one pass read every datagram there was");
	receiver.receive_available(sockets.receiver);
	check(match.peer.link.recovery.get().socket.datagrams == 2 * pass);
}
#endif
