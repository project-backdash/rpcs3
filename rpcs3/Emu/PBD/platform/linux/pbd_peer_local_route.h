#pragma once

#include "Emu/PBD/platform/pbd_socket.h"
#include <cstdint>

namespace pbd::peer_local_route
{
	// A pinned public IPv6 socket cannot receive on ::1. This companion uses the same authenticated stream.
	class socket
	{
		pbd::socket::handle value = pbd::socket::invalid;
		std::uint16_t bound_port = 0;

	public:
		~socket()
		{
			close();
		}
		void close()
		{
			if (value != pbd::socket::invalid)
				pbd::socket::close(value);
			value = pbd::socket::invalid;
			bound_port = 0;
		}
		bool open()
		{
			close();
			value = ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
			if (value == pbd::socket::invalid)
				return false;
			sockaddr_in6 local{};
			local.sin6_family = AF_INET6;
			local.sin6_addr.s6_addr[15] = 1;
			pbd::socket::option_value v6only = 1;
			pbd::socket::address_length size = sizeof(local);
			if (::setsockopt(value, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6only), sizeof(v6only)) ||
				::bind(value, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) ||
				::getsockname(value, reinterpret_cast<sockaddr*>(&local), &size) || !pbd::socket::nonblocking(value))
			{
				close();
				return false;
			}
			bound_port = ntohs(local.sin6_port);
			return true;
		}
		pbd::socket::handle handle() const
		{
			return value;
		}
		std::uint16_t port() const
		{
			return bound_port;
		}
		pbd::socket::handle sender(pbd::socket::handle direct, bool loopback) const
		{
			return loopback && value != pbd::socket::invalid ? value : direct;
		}
	};
} // namespace pbd::peer_local_route
