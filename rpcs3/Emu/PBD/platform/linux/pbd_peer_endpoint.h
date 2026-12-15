#pragma once
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/platform/pbd_socket.h"
namespace pbd::peer_endpoint
{
	// PBD_PEER_ADDRESS accepts IPv6 literals without brackets or a zone id and maps IPv4-mapped literals to IPv4.
	// Other text must be a dotted quad.
	inline std::optional<endpoint> parse_address(const char* text, std::uint16_t port_network)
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

	// Fills a sockaddr for sendto and returns its length (0 for an endpoint without a family).
	inline int to_sockaddr(const endpoint& value, sockaddr_storage& out) noexcept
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

	// The global unicast address (2000::/3) Windows sends to an IPv6 peer from right now: a UDP socket connected to the peer
	// reports the source it chose (connecting a UDP socket sends nothing). Empty for an IPv4 peer, without a route, or when the
	// choice is not global unicast.
	inline std::optional<in6_addr> v6_source_toward(const endpoint& peer) noexcept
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

	// The source recvfrom reported (family none if it is neither IPv4 nor IPv6, which then matches no target).
	inline endpoint from_sockaddr(const sockaddr_storage& in, int length) noexcept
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
