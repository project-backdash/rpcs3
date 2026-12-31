// These steps open the peer link's UDP socket and bind it toward the other peer before the first datagram.
#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/platform/pbd_peer_endpoint.h"
#include "Emu/PBD/platform/pbd_socket.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"

#include <array>
#include <cstring>
#include <optional>
#include <string>

#if defined(_WIN32) || defined(__linux__)
namespace pbd::peer_endpoint
{
	std::optional<endpoint> parse_address(const char* text, std::uint16_t port_network)
	{
		in6_addr v6{};
		if (::inet_pton(AF_INET6, text, &v6) == 1)
		{
			std::array<std::uint8_t, 16> bytes{};
			std::memcpy(bytes.data(), &v6, 16);
			if (is_v4_mapped(bytes))
			{
				std::uint32_t mapped = 0;
				std::memcpy(&mapped, bytes.data() + 12, 4);
				return make_v4(mapped, port_network);
			}
			return make_v6(bytes, port_network);
		}
		// Dotted quad only: inet_addr also takes "1", "127.1" and octal or hex parts, which is not what the launcher sends. Broadcast is no peer.
		in_addr v4{};
		if (::inet_pton(AF_INET, text, &v4) != 1 || v4.s_addr == INADDR_NONE)
			return std::nullopt;
		return make_v4(v4.s_addr, port_network);
	}

	std::optional<std::array<std::uint8_t, 16>> v6_source_toward(const endpoint& peer) noexcept
	{
		if (peer.kind != family::v6)
			return std::nullopt;
		const pbd::socket::handle route_socket = ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
		if (route_socket == pbd::socket::invalid)
			return std::nullopt;
		sockaddr_storage target{};
		const int target_len = to_sockaddr(peer, target);
		sockaddr_in6 chosen{};
		pbd::socket::address_length chosen_len = static_cast<int>(sizeof(chosen));
		const bool known = ::connect(route_socket, reinterpret_cast<const sockaddr*>(&target), target_len) == 0 &&
		                   ::getsockname(route_socket, reinterpret_cast<sockaddr*>(&chosen), &chosen_len) == 0 && chosen.sin6_family == AF_INET6;
		pbd::socket::close(route_socket);
		std::array<std::uint8_t, 16> bytes{};
		std::memcpy(bytes.data(), &chosen.sin6_addr, 16);
		if (!known || (bytes[0] & 0xe0) != 0x20)
			return std::nullopt;
		return bytes;
	}

	int to_sockaddr(const endpoint& value, sockaddr_storage& out) noexcept
	{
		out = {};
		if (value.kind == family::v4)
		{
			auto& target = reinterpret_cast<sockaddr_in&>(out);
			target.sin_family = AF_INET;
			std::memcpy(&target.sin_addr, value.address.data(), 4);
			target.sin_port = value.port;
			return static_cast<int>(sizeof(sockaddr_in));
		}
		if (value.kind == family::v6)
		{
			auto& target = reinterpret_cast<sockaddr_in6&>(out);
			target.sin6_family = AF_INET6;
			std::memcpy(&target.sin6_addr, value.address.data(), 16);
			target.sin6_port = value.port;
			return static_cast<int>(sizeof(sockaddr_in6));
		}
		return 0;
	}

	endpoint from_sockaddr(const sockaddr_storage& in, int length) noexcept
	{
		endpoint result;
		if (in.ss_family == AF_INET && length >= static_cast<int>(sizeof(sockaddr_in)))
		{
			const auto& source = reinterpret_cast<const sockaddr_in&>(in);
			result.kind = family::v4;
			std::memcpy(result.address.data(), &source.sin_addr, 4);
			result.port = source.sin_port;
		}
		else if (in.ss_family == AF_INET6 && length >= static_cast<int>(sizeof(sockaddr_in6)))
		{
			const auto& source = reinterpret_cast<const sockaddr_in6&>(in);
			result.kind = family::v6;
			std::memcpy(result.address.data(), &source.sin6_addr, 16);
			result.port = source.sin6_port;
		}
		return result;
	}
} // namespace pbd::peer_endpoint

namespace pbd::peer_transport
{
	datagram receive(socket::handle receiving, std::span<char> bytes)
	{
		sockaddr_storage from{};
		socket::address_length length = sizeof(from);
		std::uint64_t arrival = 0;
		const auto received = socket::receive(receiving, bytes.data(), static_cast<int>(bytes.size()), from, length, [&]
			{
				arrival = steady_us();
			});
		return {received.status, received.size, peer_endpoint::from_sockaddr(from, static_cast<int>(length)), arrival};
	}

	int send(socket::handle sending, std::span<const std::uint8_t> bytes, const peer_endpoint::endpoint& endpoint)
	{
		sockaddr_storage target{};
		const int length = peer_endpoint::to_sockaddr(endpoint, target);
		return ::sendto(sending, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0,
			reinterpret_cast<const sockaddr*>(&target), length);
	}

	std::optional<peer_endpoint::endpoint> address(const char* text, std::uint16_t port)
	{
		return peer_endpoint::parse_address(text, htons(port));
	}
} // namespace pbd::peer_transport

using namespace pbd::session_runtime;

void pbd::session_runtime::open_peer_socket(const pbd::configuration::environment& switches, peer_state::link_state& link)
{
	require(pbd::socket::startup(), "peer_socket_startup_failed");
	link.socket_started = true;
	const auto remote = pbd::peer_endpoint::parse_address(link.address.data(), htons(static_cast<u16>(link.remote_port)));
	require(remote.has_value(), "peer_address_invalid");
	const bool remote_v6 = remote->kind == pbd::peer_endpoint::family::v6;
	const pbd::socket::handle sock = ::socket(remote_v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	require(sock != pbd::socket::invalid, "peer_socket_failed");
	link.socket_handle = static_cast<u64>(sock);
	require_peer_key(switches, link, *remote);
	const bool loopback_only = pbd::peer_endpoint::is_loopback(*remote);
	const auto error = pbd::peer_endpoint::bind_socket(*remote, htons(static_cast<u16>(link.local_port)), [&]
		{
			pbd::socket::option_value v6only = 1;
			return ::setsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6only), sizeof(v6only)) == 0;
		},
		[&]
		{
			return pbd::peer_endpoint::v6_source_toward(*remote);
		},
		[&](const auto& local)
		{
			sockaddr_storage address{};
			const auto length = pbd::peer_endpoint::to_sockaddr(local, address);
			return ::bind(sock, reinterpret_cast<const sockaddr*>(&address), static_cast<pbd::socket::address_length>(length)) == 0;
		},
		[&](const auto& local, bool pinned)
		{
			pbd::peer_endpoint::report_binding(*remote, local, pinned, pbd::peer_endpoint::private_label,
				[](const auto& peer, const auto& source)
				{
					pbd_session_log.notice("Netplay: IPv6 session to %s, sending from %s", peer, source);
				});
		});
	require(!error, error);
	if (remote_v6 && !loopback_only && link.relay_socket.open())
		link.relay_local_port = link.relay_socket.port();
	// The socket is not connected; datagrams go to the current target (sendto) and arrive from
	// anywhere (recvfrom). A key authenticates every payload before its codec or source can change state.
	link.target.store(*remote);
	require(pbd::socket::nonblocking(sock), "peer_nonblocking_failed");
}
#endif
