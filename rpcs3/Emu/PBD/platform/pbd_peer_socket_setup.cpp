// These steps open the peer link's UDP socket and bind it toward the other peer before the first datagram.
#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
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

	std::optional<in6_addr> v6_source_toward(const endpoint& peer) noexcept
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
		return chosen.sin6_addr;
	}
} // namespace pbd::peer_endpoint

using namespace pbd::session_runtime;

static void bind_socket(u32 local_port, pbd::socket::handle sock,
	const std::optional<pbd::peer_endpoint::endpoint>& remote, bool remote_v6, bool loopback_only)
{
	if (remote_v6)
	{
		// IPv6-only, so this socket never sees IPv4-mapped traffic and every source it reports is IPv6. It binds
		// the same port number the IPv4 path would have used.
		pbd::socket::option_value v6only = 1;
		require(::setsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6only), sizeof(v6only)) == 0, "peer_v6only_failed");
		sockaddr_in6 local{};
		local.sin6_family = AF_INET6;
		local.sin6_port = htons(static_cast<u16>(local_port));
		// A loopback peer binds ::1. Otherwise the socket binds the address the system sends to this peer from now:
		// the one the launcher's handshake (bound to the zero address) just used, the only one the other side's
		// firewall lets through. Bound to the zero address, the system chooses the source per send, so a temporary (privacy)
		// address replaced mid-set (about daily) can move later sends to the fresh one, which that firewall drops.
		// Without that address, or if binding it fails, the zero address (in6addr_any) is bound and accepts
		// datagrams on every interface.
		bool pinned = false;
		if (loopback_only)
			local.sin6_addr.s6_addr[15] = 1;
		else if (const auto source = pbd::peer_endpoint::v6_source_toward(*remote))
		{
			local.sin6_addr = *source;
			pinned = true;
		}
		bool bind_ok = ::bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0;
		if (!bind_ok && pinned)
		{
			local.sin6_addr = in6_addr{};
			pinned = false;
			bind_ok = ::bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0;
		}
		require(local.sin6_port != remote->port || std::memcmp(local.sin6_addr.s6_addr, remote->address.data(), 16) != 0, "peer_self_endpoint");
		require(bind_ok, "peer_bind_failed");
		if (!loopback_only)
		{
			auto bound_at = *remote;
			std::memcpy(bound_at.address.data(), &local.sin6_addr, 16);
			bound_at.port = local.sin6_port;
			pbd_session_log.notice("Netplay: IPv6 session to %s, sending from %s", pbd::peer_endpoint::private_label(*remote),
				pinned ? pbd::peer_endpoint::private_label(bound_at) : std::string("the address the system picks per send"));
		}
	}
	else
	{
		sockaddr_in local{};
		local.sin_family = AF_INET;
		local.sin_port = htons(static_cast<u16>(local_port));
		// A loopback peer binds loopback; a LAN peer must accept datagrams on the real interface.
		local.sin_addr.s_addr = loopback_only ? htonl(INADDR_LOOPBACK) : htonl(INADDR_ANY);
		require(local.sin_port != remote->port || std::memcmp(&local.sin_addr, remote->address.data(), 4) != 0, "peer_self_endpoint");
		require(::bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0, "peer_bind_failed");
	}
}

void pbd::session_runtime::open_peer_socket(const pbd::configuration::environment& switches, peer_state::link_state& link)
{
	require(pbd::socket::startup(), "peer_socket_startup_failed");
	link.socket_started = true;
	const auto remote = pbd::peer_endpoint::parse_address(link.address.data(), htons(static_cast<u16>(link.remote_port)));
	const bool remote_v6 = remote && remote->kind == pbd::peer_endpoint::family::v6;
	const pbd::socket::handle sock = ::socket(remote_v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	require(sock != pbd::socket::invalid, "peer_socket_failed");
	link.socket_handle = static_cast<u64>(sock);
	require(remote.has_value(), "peer_address_invalid");
	require_peer_key(switches, link, *remote);
	const bool loopback_only = pbd::peer_endpoint::is_loopback(*remote);
	bind_socket(link.local_port, sock, remote, remote_v6, loopback_only);
	if (remote_v6 && !loopback_only && link.relay_socket.open())
		link.relay_local_port = link.relay_socket.port();
	// The socket is not connected; datagrams go to the current target (sendto) and arrive from
	// anywhere (recvfrom). A key authenticates every payload before its codec or source can change state.
	link.target.store(*remote);
	require(pbd::socket::nonblocking(sock), "peer_nonblocking_failed");
}
#endif
