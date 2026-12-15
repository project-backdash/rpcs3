#include "pbd_test.h"

#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#ifdef __linux__
#include "Emu/PBD/platform/linux/pbd_peer_key_transport.h"
#include <thread>

using pbd::test::check;

namespace
{
	using namespace pbd::peer_key_pipe;

	struct socket_pair
	{
		int sockets[2]{-1, -1};
		socket_pair()
		{
			check(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
		}
		~socket_pair()
		{
			::close(sockets[0]);
			::close(sockets[1]);
		}
	};

	response_bytes response()
	{
		response_bytes bytes{};
		std::copy(magic.begin(), magic.end(), bytes.begin());
		pbd::peer_auth::detail::store(std::span(bytes), 8, std::uint32_t{1});
		pbd::peer_auth::detail::store(std::span(bytes), 12, std::uint32_t{1});
		for (std::size_t i = 16; i < bytes.size(); ++i)
			bytes[i] = static_cast<std::uint8_t>(i);
		return bytes;
	}
} // namespace

PBD_TEST(PbdPeerKeyPipe, SocketPairMatchesLauncherFrames)
{
	using namespace pbd::peer_key_pipe;
	socket_pair pair;
	nonce inherited{};
	for (std::size_t i = 0; i < inherited.size(); ++i)
		inherited[i] = static_cast<std::uint8_t>(i + 1);
	auto outgoing = request(1, 0x12345678, "set-one", inherited);
	check(outgoing);
	const auto deadline = detail::clock::now() + std::chrono::seconds(2);
	bool server_ok = false;
	std::jthread server([&]
		{
			request_bytes received{};
			if (!detail::transfer(pair.sockets[1], received, false, deadline))
				return;
			request_bytes expected{};
			std::copy(magic.begin(), magic.end(), expected.begin());
			expected[8] = 1;
			expected[12] = 1;
			expected[16] = 0x78;
			expected[17] = 0x56;
			expected[18] = 0x34;
			expected[19] = 0x12;
			expected[20] = 7;
			std::copy(inherited.begin(), inherited.end(), expected.begin() + 24);
			constexpr std::string_view id = "set-one";
			std::copy(id.begin(), id.end(), expected.begin() + 56);
			if (received != expected)
				return;
			auto reply = response();
			// Stream fragments may end inside any header or key field.
			for (auto& byte : reply)
				if (!detail::transfer(pair.sockets[1], std::span(&byte, 1), true, deadline))
					return;
			ack_bytes ack{}, expected_ack{};
			std::copy(magic.begin(), magic.end(), expected_ack.begin());
			expected_ack[8] = 1;
			expected_ack[12] = 2;
			server_ok = detail::transfer(pair.sockets[1], ack, false, deadline) && ack == expected_ack;
		});
	pbd::peer_auth::state state;
	const bool installed = detail::exchange(state, pair.sockets[0], *outgoing, 1, deadline);
	server.join();
	check(installed && server_ok && state.can_learn());
	const auto reply = response();
	const auto key = read_response(reply);
	check(key);
	pbd::peer_auth::state opponent;
	check(opponent.install(*key, 0));
	std::array<std::uint8_t, pbd::peer_auth::maximum_bytes> wire{};
	constexpr std::array<std::uint8_t, 3> payload{4, 5, 6};
	const auto size = state.send(payload, wire);
	const auto opened = opponent.receive(std::span(wire).first(size));
	check(opened && std::equal(opened->payload.begin(), opened->payload.end(), payload.begin(), payload.end()));
}

PBD_TEST(PbdPeerKeyPipe, SocketPairRejectsMalformedAndTruncatedResponses)
{
	using namespace pbd::peer_key_pipe;
	for (const int fault : {0, 8, 12, 47})
	{
		socket_pair pair;
		auto outgoing = request(0, 42, "set", {});
		check(outgoing);
		const auto deadline = detail::clock::now() + std::chrono::seconds(2);
		std::jthread server([&]
			{
				request_bytes received{};
				if (!detail::transfer(pair.sockets[1], received, false, deadline))
					return;
				auto reply = response();
				if (fault != 47)
					reply[fault] ^= 1;
				detail::transfer(pair.sockets[1], std::span(reply).first(fault == 47 ? 47 : 48), true, deadline);
				::shutdown(pair.sockets[1], SHUT_WR);
			});
		pbd::peer_auth::state state;
		const bool installed = detail::exchange(state, pair.sockets[0], *outgoing, 0, deadline);
		server.join();
		check(!installed && !state.can_learn() && state.epoch() == 0);
	}
}

PBD_TEST(PbdPeerKeyPipe, FailedAcknowledgementRetiresInstalledKey)
{
	using namespace pbd::peer_key_pipe;
	socket_pair pair;
	auto outgoing = request(0, 42, "set", {});
	check(outgoing);
	const auto deadline = detail::clock::now() + std::chrono::seconds(2);
	std::jthread server([&]
		{
			request_bytes received{};
			if (!detail::transfer(pair.sockets[1], received, false, deadline))
				return;
			::shutdown(pair.sockets[1], SHUT_RD);
			auto reply = response();
			detail::transfer(pair.sockets[1], reply, true, deadline);
		});
	pbd::peer_auth::state state;
	const bool installed = detail::exchange(state, pair.sockets[0], *outgoing, 0, deadline);
	server.join();
	check(!installed && state.retired() && !state.can_learn());
}

PBD_TEST(PbdPeerKeyPipe, SocketTransferHonorsDeadlineAndDisconnect)
{
	using namespace pbd::peer_key_pipe;
	socket_pair pair;
	response_bytes bytes{};
	check(!detail::transfer(pair.sockets[0], bytes, false, detail::clock::now()));
	::shutdown(pair.sockets[1], SHUT_WR);
	check(!detail::transfer(pair.sockets[0], bytes, false, detail::clock::now() + std::chrono::seconds(2)));
}

namespace
{
	struct inherited_environment
	{
		std::array<const char*, 3> names{"PBD_PEER_AUTH_PIPE", "PBD_PEER_AUTH_NONCE", "PBD_PEER_AUTH_SET_ID"};
		std::array<std::optional<std::string>, 3> saved;
		inherited_environment()
		{
			for (std::size_t i = 0; i < names.size(); ++i)
			{
				if (const auto value = pbd::env::find(names[i]))
					saved[i] = value;
				::unsetenv(names[i]);
			}
			pbd::configuration::capture();
		}
		~inherited_environment()
		{
			for (std::size_t i = 0; i < names.size(); ++i)
			{
				if (saved[i])
					::setenv(names[i], saved[i]->c_str(), 1);
				else
					::unsetenv(names[i]);
			}
			pbd::configuration::capture();
		}
	};

	// Sets a switch and refreshes the environment snapshot the key pipe reads.
	int set_switch(const char* name, const char* value)
	{
		const int result = ::setenv(name, value, 1);
		pbd::configuration::capture();
		return result;
	}
} // namespace

PBD_TEST(PbdPeerKeyPipe, InheritedEndpointAndNonceAreUsedExactly)
{
	using namespace pbd::peer_key_pipe;
	inherited_environment environment;
	check(!inherited_descriptor());
	const std::string endpoint = "/custom/runtime/pbd-peer-key-00000000-0000-4000-8000-000000000000.sock";
	const std::string hex = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
	check(set_switch("PBD_PEER_AUTH_PIPE", endpoint.c_str()) == 0);
	check(set_switch("PBD_PEER_AUTH_NONCE", hex.c_str()) == 0);
	check(set_switch("PBD_PEER_AUTH_SET_ID", "standby") == 0);
	const auto inherited = inherited_descriptor();
	check(inherited && inherited->path == endpoint && inherited->initial_set_id == "standby");
	for (std::size_t i = 0; i < inherited->child_nonce.size(); ++i)
		check(inherited->child_nonce[i] == i);
	for (const auto invalid : {"", "00", "000102030405060708090A0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
			 "000102030405060708090g0b0c0d0e0f101112131415161718191a1b1c1d1e1f"})
	{
		check(set_switch("PBD_PEER_AUTH_NONCE", invalid) == 0);
		check(!inherited_descriptor());
	}
	check(set_switch("PBD_PEER_AUTH_NONCE", hex.c_str()) == 0);
	for (const auto invalid : {"/tmp/pbd-peer-key-short.sock", "/tmp/other-00000000-0000-4000-8000-000000000000.sock",
			 "/tmp/pbd-peer-key-00000000-0000-4000-8000-000000000000"})
	{
		check(set_switch("PBD_PEER_AUTH_PIPE", invalid) == 0);
		check(!inherited_descriptor());
	}
	const auto too_long = "/" + std::string(sizeof(sockaddr_un{}.sun_path), 'a') + endpoint;
	check(set_switch("PBD_PEER_AUTH_PIPE", too_long.c_str()) == 0);
	check(!inherited_descriptor());
	check(set_switch("PBD_PEER_AUTH_PIPE", endpoint.c_str()) == 0);
	for (const auto invalid : {std::string{}, std::string("two words"), std::string(65, 'x'), std::string(1, '\x7f')})
	{
		check(set_switch("PBD_PEER_AUTH_SET_ID", invalid.c_str()) == 0);
		check(!inherited_descriptor());
	}
}
PBD_TEST(PbdPeerKeyPipe, UnixEndpointRotatesNextSetAndRejectsReusedKey)
{
	using namespace pbd::peer_key_pipe;
	char directory[] = "/tmp/pbd-key-test-XXXXXX";
	check(::mkdtemp(directory));
	struct endpoint_cleanup
	{
		std::string directory, path;
		~endpoint_cleanup()
		{
			::unlink(path.c_str());
			::rmdir(directory.c_str());
		}
	} cleanup{directory, std::string(directory) + "/key.sock"};
	detail::handle listener{::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
	check(listener.value >= 0);
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	std::memcpy(address.sun_path, cleanup.path.c_str(), cleanup.path.size() + 1);
	check(::bind(listener.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0);
	check(::listen(listener.value, 1) == 0);
	const descriptor pipe{cleanup.path, {}, "first"};
	pbd::peer_auth::state state, opponent;
	for (unsigned step = 0; step < 3; ++step)
	{
		const std::string id = step ? "next" : "first";
		auto reply = response();
		if (step)
			reply[16] ^= 1;
		const auto secret = read_response(reply);
		check(secret);
		const auto expected = request(1, 42, id, pipe.child_nonce);
		const auto deadline = detail::clock::now() + std::chrono::seconds(2);
		bool server_ok = false;
		std::jthread server([&]
			{
				if (!detail::ready(listener.value, POLLIN, deadline))
					return;
				detail::handle client{::accept(listener.value, nullptr, nullptr)};
				request_bytes received{};
				if (client.value < 0 || !detail::transfer(client.value, received, false, deadline) || received != *expected ||
					!detail::transfer(client.value, reply, true, deadline))
					return;
				ack_bytes ack{}, expected_ack{};
				std::copy(magic.begin(), magic.end(), expected_ack.begin());
				pbd::peer_auth::detail::store(std::span(expected_ack), 8, std::uint32_t{1});
				pbd::peer_auth::detail::store(std::span(expected_ack), 12, std::uint32_t{2});
				const bool acknowledged = detail::transfer(client.value, ack, false, deadline);
				server_ok = step == 2 ? !acknowledged : acknowledged && ack == expected_ack;
			});
		const auto previous_epoch = state.epoch();
		const bool installed = install(state, pipe, 1, 42, id);
		server.join();
		check(server_ok && installed == (step < 2));
		if (step == 2)
		{
			check(state.epoch() == previous_epoch);
			continue;
		}
		check(!state.current(previous_epoch) && state.epoch() == previous_epoch + 1);
		check(opponent.install(*secret, 0));
		std::array<std::uint8_t, pbd::peer_auth::maximum_bytes> wire{};
		constexpr std::array<std::uint8_t, 1> payload{7};
		const auto size = state.send(payload, wire);
		const auto opened = opponent.receive(std::span(wire).first(size));
		check(opened && opened->payload[0] == 7);
	}
}
#endif
