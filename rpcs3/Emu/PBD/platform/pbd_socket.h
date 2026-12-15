#pragma once

#include <cstddef>
#include <cstdint>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace pbd::socket
{
#ifdef _WIN32
	using handle = SOCKET;
	using address_length = int;
	using option_value = DWORD;
	inline constexpr handle invalid = INVALID_SOCKET;
#else
	using handle = int;
	using address_length = socklen_t;
	using option_value = int;
	inline constexpr handle invalid = -1;
#endif

	enum class receive_status
	{
		bytes,
		nothing,
		too_large,
		peer_unavailable,
		failed,
	};
	struct received
	{
		receive_status status;
		int size;
	};

	inline bool startup()
	{
#ifdef _WIN32
		WSADATA wsa{};
		return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
		return true;
#endif
	}
	inline void cleanup()
	{
#ifdef _WIN32
		::WSACleanup();
#endif
	}
	inline void close(handle value)
	{
#ifdef _WIN32
		::closesocket(value);
#else
		::close(value);
#endif
	}
	inline bool nonblocking(handle value)
	{
#ifdef _WIN32
		u_long enabled = 1;
		return ioctlsocket(value, FIONBIO, &enabled) == 0;
#else
		const int flags = ::fcntl(value, F_GETFL, 0);
		return flags >= 0 && ::fcntl(value, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
	}

	inline int send_error(int result)
	{
#ifdef _WIN32
		return result == SOCKET_ERROR ? WSAGetLastError() : 0;
#else
		return result < 0 ? errno : 0;
#endif
	}

	inline receive_status receive_error(int error)
	{
#ifdef _WIN32
		if (error == WSAEMSGSIZE)
			return receive_status::too_large;
		if (error == WSAEWOULDBLOCK)
			return receive_status::nothing;
		if (error == WSAECONNRESET)
			return receive_status::peer_unavailable;
#else
		if (error == EMSGSIZE)
			return receive_status::too_large;
		if (error == EAGAIN || error == EWOULDBLOCK || error == EINTR)
			return receive_status::nothing;
		if (error == ECONNREFUSED || error == ECONNRESET)
			return receive_status::peer_unavailable;
#endif
		return receive_status::failed;
	}
	template <typename Arrived>
	inline received receive(handle value, char* bytes, int capacity, sockaddr_storage& source, address_length& length, Arrived arrived)
	{
#ifdef _WIN32
		const int n = ::recvfrom(value, bytes, capacity, 0, reinterpret_cast<sockaddr*>(&source), &length);
		arrived();
		return {n < 0 ? receive_error(WSAGetLastError()) : receive_status::bytes, n};
#else
		// Linux recvfrom otherwise returns only the copied prefix, making a truncated authenticated datagram look complete.
		const auto n = ::recvfrom(value, bytes, static_cast<std::size_t>(capacity), MSG_TRUNC, reinterpret_cast<sockaddr*>(&source), &length);
		const int error = n < 0 ? errno : 0;
		arrived();
		if (n < 0)
			return {receive_error(error), -1};
		if (n > capacity)
			return {receive_status::too_large, -1};
		return {receive_status::bytes, static_cast<int>(n)};
#endif
	}
	inline received receive(handle value, char* bytes, int capacity, sockaddr_storage& source, address_length& length)
	{
		return receive(value, bytes, capacity, source, length, [] {});
	}
	struct readiness
	{
		bool direct = false, local = false;
	};
	inline readiness readable(handle direct, handle local)
	{
#ifdef _WIN32
		fd_set set;
		FD_ZERO(&set);
		FD_SET(direct, &set);
		if (local != invalid)
			FD_SET(local, &set);
		timeval tv{0, 20000};
		if (::select(0, &set, nullptr, nullptr, &tv) <= 0)
			return {};
		return {FD_ISSET(direct, &set) != 0, local != invalid && FD_ISSET(local, &set) != 0};
#else
		// poll accepts Linux descriptor numbers beyond FD_SETSIZE without indexing an fd_set out of bounds.
		pollfd waits[]{{direct, POLLIN, 0}, {local, POLLIN, 0}};
		if (::poll(waits, 2, 20) <= 0)
			return {};
		return {bool(waits[0].revents & (POLLIN | POLLERR)), bool(waits[1].revents & (POLLIN | POLLERR))};
#endif
	}
} // namespace pbd::socket
