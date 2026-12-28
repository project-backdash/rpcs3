#include "Emu/PBD/platform/pbd_socket.h"

#include <chrono>
#include <thread>

namespace pbd::socket
{
	namespace
	{
		// A wait that fails returns at once. The time passes here instead, so a broken socket cannot make its thread spin.
		readiness failed_wait(int error)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(wait_ms));
			return {.error = error};
		}
	} // namespace

	bool startup()
	{
#ifdef _WIN32
		WSADATA wsa{};
		return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
		return true;
#endif
	}

	void cleanup()
	{
#ifdef _WIN32
		::WSACleanup();
#endif
	}

	void close(handle value)
	{
#ifdef _WIN32
		::closesocket(value);
#else
		::close(value);
#endif
	}

	bool nonblocking(handle value)
	{
#ifdef _WIN32
		u_long enabled = 1;
		return ioctlsocket(value, FIONBIO, &enabled) == 0;
#else
		const int flags = ::fcntl(value, F_GETFL, 0);
		return flags >= 0 && ::fcntl(value, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
	}

	int send_error(int result)
	{
#ifdef _WIN32
		return result == SOCKET_ERROR ? WSAGetLastError() : 0;
#else
		return result < 0 ? errno : 0;
#endif
	}

	receive_status receive_error(int error)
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

	received receive(handle value, char* bytes, int capacity, sockaddr_storage& source, address_length& length)
	{
		return receive(value, bytes, capacity, source, length, [] {});
	}

	readiness readable(handle direct, handle local)
	{
#ifdef _WIN32
		fd_set set;
		FD_ZERO(&set);
		FD_SET(direct, &set);
		if (local != invalid)
			FD_SET(local, &set);
		timeval tv{0, wait_ms * 1000};
		const int ready = ::select(0, &set, nullptr, nullptr, &tv);
		if (ready == SOCKET_ERROR)
			return failed_wait(WSAGetLastError());
		if (ready == 0)
			return {};
		return {FD_ISSET(direct, &set) != 0, local != invalid && FD_ISSET(local, &set) != 0};
#else
		// poll accepts Linux descriptor numbers beyond FD_SETSIZE without indexing an fd_set out of bounds.
		pollfd waits[]{{direct, POLLIN, 0}, {local, POLLIN, 0}};
		const int ready = ::poll(waits, 2, wait_ms);
		if (ready < 0 && errno != EINTR)
			return failed_wait(errno);
		if (ready <= 0)
			return {};
		// A closed descriptor is no error of poll itself.
		if ((waits[0].revents | waits[1].revents) & POLLNVAL)
			return failed_wait(EBADF);
		return {bool(waits[0].revents & (POLLIN | POLLERR)), bool(waits[1].revents & (POLLIN | POLLERR))};
#endif
	}
} // namespace pbd::socket
