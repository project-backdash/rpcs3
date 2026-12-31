#pragma once

#include "Emu/PBD/platform/pbd_socket.h"
#include <cstdint>

namespace pbd::peer_local_route
{
	// The match's own socket is bound to one public IPv6 address, so it cannot receive on ::1, where the relay on this PC
	// answers. This second socket can, and carries the same authenticated packets.
	class socket
	{
		pbd::socket::handle value = pbd::socket::invalid;
		std::uint16_t bound_port = 0;

	public:
		socket() = default;
		socket(const socket&) = delete;
		socket& operator=(const socket&) = delete;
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
		bool open();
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
