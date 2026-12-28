#include "Emu/PBD/platform/pbd_peer_local_route.h"

namespace pbd::peer_local_route
{
	bool socket::open()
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
} // namespace pbd::peer_local_route
