#pragma once
#include "pbd_socket.h"
#ifdef _WIN32
#include "windows/pbd_peer_endpoint.h"
#elif defined(__linux__)
#include "linux/pbd_peer_endpoint.h"
#endif

#if defined(_WIN32) || defined(__linux__)
#include <chrono>
#include <span>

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
				arrival = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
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
