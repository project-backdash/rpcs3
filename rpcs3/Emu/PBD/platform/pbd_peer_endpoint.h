#pragma once
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/platform/pbd_socket.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

#if defined(_WIN32) || defined(__linux__)
namespace pbd::peer_endpoint
{
	// PBD_PEER_ADDRESS accepts IPv6 literals without brackets or a zone id and maps IPv4-mapped literals to IPv4.
	// Other text must be a dotted quad.
	std::optional<endpoint> parse_address(const char* text, std::uint16_t port_network);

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

	// The global unicast address (2000::/3) this PC sends to an IPv6 peer from right now: a UDP socket connected to the peer
	// reports the source it chose (connecting a UDP socket sends nothing). Empty for an IPv4 peer, without a route, or when the
	// choice is not global unicast.
	std::optional<in6_addr> v6_source_toward(const endpoint& peer) noexcept;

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

namespace pbd::peer_transport
{
	struct datagram
	{
		socket::receive_status status;
		int size;
		peer_endpoint::endpoint source;
		std::uint64_t arrival_us;
	};
	// Both receiver modes timestamp immediately after the same host receive, before address conversion or authentication.
	inline datagram receive(socket::handle receiving, std::span<char> bytes)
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
	inline int send(socket::handle sending, std::span<const std::uint8_t> bytes, const peer_endpoint::endpoint& endpoint)
	{
		sockaddr_storage target{};
		const int length = peer_endpoint::to_sockaddr(endpoint, target);
		return ::sendto(sending, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0,
			reinterpret_cast<const sockaddr*>(&target), length);
	}
	inline std::optional<peer_endpoint::endpoint> address(const char* text, std::uint16_t port)
	{
		return peer_endpoint::parse_address(text, htons(port));
	}
} // namespace pbd::peer_transport
#endif
