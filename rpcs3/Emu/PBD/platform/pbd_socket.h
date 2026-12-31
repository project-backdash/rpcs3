#pragma once

#include <cstddef>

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

	bool startup();
	void cleanup();
	void close(handle value);
	bool nonblocking(handle value);
	int send_error(int result);
	receive_status receive_error(int error);
	template <typename Arrived>
	inline received receive(handle value, char* bytes, int capacity, sockaddr_storage& source, address_length& length, Arrived arrived)
	{
#ifdef _WIN32
		const int n = ::recvfrom(value, bytes, capacity, 0, reinterpret_cast<sockaddr*>(&source), &length);
		const int error = n < 0 ? WSAGetLastError() : 0;
		arrived();
		return {n < 0 ? receive_error(error) : receive_status::bytes, n};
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
	received receive(handle value, char* bytes, int capacity, sockaddr_storage& source, address_length& length);
	struct readiness
	{
		bool direct = false, local = false;
		int error = 0; // The system's error when the wait itself failed.
	};
	inline constexpr int wait_ms = 20;
	// Waits up to wait_ms for a datagram on either socket.
	readiness readable(handle direct, handle local);
} // namespace pbd::socket
