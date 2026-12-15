void bind_socket(SOCKET sock, const auto& remote, bool remote_v6, bool loopback_only)
{
	if (remote_v6)
	{
		// IPv6-only, so this socket never sees IPv4-mapped traffic and every source it reports is IPv6. It binds
		// the same port number the IPv4 path would have used.
		DWORD v6only = 1;
		require(::setsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6only), sizeof(v6only)) == 0, "peer_v6only_failed");
		sockaddr_in6 local{};
		local.sin6_family = AF_INET6;
		local.sin6_port = htons(static_cast<u16>(match.peer.link.local_port));
		// A loopback peer binds ::1. Otherwise the socket binds the address Windows sends to this peer from now:
		// the one the launcher's handshake (bound to the zero address) just used, the only one the other side's
		// firewall lets through. Bound to the zero address, Windows chooses the source per send, so a temporary (privacy)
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
				pinned ? pbd::peer_endpoint::private_label(bound_at) : std::string("the address Windows picks per send"));
		}
	}
	else
	{
		sockaddr_in local{};
		local.sin_family = AF_INET;
		local.sin_port = htons(static_cast<u16>(match.peer.link.local_port));
		// A loopback peer binds loopback; a LAN peer must accept datagrams on the real interface.
		local.sin_addr.s_addr = loopback_only ? htonl(INADDR_LOOPBACK) : htonl(INADDR_ANY);
		require(local.sin_port != remote->port || std::memcmp(&local.sin_addr, remote->address.data(), 4) != 0, "peer_self_endpoint");
		require(::bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0, "peer_bind_failed");
	}
}

void configure_socket()
{
	WSADATA wsa{};
	require(WSAStartup(MAKEWORD(2, 2), &wsa) == 0, "peer_wsastartup_failed");
	match.peer.link.wsa_started = true;
	const auto remote = pbd::peer_endpoint::parse_address(match.peer.link.address.data(), htons(static_cast<u16>(match.peer.link.remote_port)));
	const bool remote_v6 = remote && remote->kind == pbd::peer_endpoint::family::v6;
	const SOCKET sock = ::socket(remote_v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	require(sock != INVALID_SOCKET, "peer_socket_failed");
	match.peer.link.socket_handle = static_cast<u64>(sock);
	require(remote.has_value(), "peer_address_invalid");
	const bool loopback_only = pbd::peer_endpoint::is_loopback(*remote);
	bind_socket(sock, remote, remote_v6, loopback_only);
	if (remote_v6 && !loopback_only && match.peer.link.relay_socket.open())
		match.peer.link.relay_local_port = match.peer.link.relay_socket.port();
	// The socket is not connected; datagrams go to the current target (sendto) and arrive from
	// anywhere (recvfrom). A required key authenticates every payload before its codec or source can change state.
	match.peer.link.target.store(*remote);
	u_long nonblocking = 1;
	require(ioctlsocket(sock, FIONBIO, &nonblocking) == 0, "peer_nonblocking_failed");
}
