#pragma once
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/platform/pbd_socket.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

#if defined(_WIN32) || defined(__linux__)
namespace pbd::peer_endpoint
{
	// A failed private label omits the entire notice. Never substitute a literal address.
	template <typename Label, typename Notice>
	void report_binding(const endpoint& remote, const endpoint& local, bool pinned, Label label, Notice notice) noexcept
	{
		pbd::try_optional([&]
			{
				notice(label(remote), pinned ? label(local) : std::string("the address the system picks per send"));
			});
	}

	// PBD_PEER_ADDRESS accepts IPv6 literals without brackets or a zone id and maps IPv4-mapped literals to IPv4.
	// Other text must be a dotted quad.
	std::optional<endpoint> parse_address(const char* text, std::uint16_t port_network);

	// Fills a sockaddr for sendto and returns its length (0 for an endpoint without a family).
	int to_sockaddr(const endpoint& value, sockaddr_storage& out) noexcept;

	// The global unicast address (2000::/3) this PC sends to an IPv6 peer from right now: a UDP socket connected to the peer
	// reports the source it chose (connecting a UDP socket sends nothing). Empty for an IPv4 peer, without a route, or when the
	// choice is not global unicast.
	std::optional<std::array<std::uint8_t, 16>> v6_source_toward(const endpoint& peer) noexcept;

	// The source recvfrom reported (family none if it is neither IPv4 nor IPv6, which then matches no target).
	endpoint from_sockaddr(const sockaddr_storage& in, int length) noexcept;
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
	datagram receive(socket::handle receiving, std::span<char> bytes);
	int send(socket::handle sending, std::span<const std::uint8_t> bytes, const peer_endpoint::endpoint& endpoint);
	std::optional<peer_endpoint::endpoint> address(const char* text, std::uint16_t port);
} // namespace pbd::peer_transport
#endif
