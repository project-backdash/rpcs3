#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/util/pbd_platform.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include "Emu/PBD/platform/pbd_os_handle.h"
#elif defined(__linux__)
#include "linux/pbd_peer_key_transport.h"
#include <cerrno>
#include <climits>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace pbd::peer_key_pipe
{
	bool available() noexcept
	{
		return platform::query(platform::service::key_delivery) == platform::availability::available;
	}

	std::optional<descriptor> inherited_descriptor()
	{
		const auto path = configuration::current().find_native("PBD_PEER_AUTH_PIPE");
		const auto secret = configuration::current().find_native("PBD_PEER_AUTH_NONCE");
		const auto set_id = configuration::current().find_native("PBD_PEER_AUTH_SET_ID");
		if (!path || !secret || !set_id)
			return {};
		const native_view pipe(path);
#ifdef _WIN32
		constexpr native_view directory = L"\\\\.\\pipe\\";
		if (!pipe.starts_with(directory) || !names_key_pipe(pipe.substr(directory.size())))
			return {};
#elif defined(__linux__)
		constexpr native_view extension = ".sock";
		if (!pipe.ends_with(extension) || pipe.size() >= sizeof(sockaddr_un{}.sun_path) ||
			!names_key_pipe(pipe.substr(0, pipe.size() - extension.size()).substr(pipe.find_last_of('/') + 1)))
			return {};
#else
		return {};
#endif
		return read_descriptor(pipe, secret, set_id);
	}

#ifdef _WIN32
	namespace detail
	{
		using clock = std::chrono::steady_clock;
		inline bool transfer(HANDLE pipe, std::span<std::uint8_t> bytes, bool writing, clock::time_point deadline)
		{
			while (!bytes.empty())
			{
				const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
				if (remaining <= 0)
					return false;
				os_handle event{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
				if (!event.value)
					return false;
				OVERLAPPED operation{};
				operation.hEvent = event.value;
				DWORD done = 0;
				const BOOL started = writing ? ::WriteFile(pipe, bytes.data(), static_cast<DWORD>(bytes.size()), &done, &operation) :
				                               ::ReadFile(pipe, bytes.data(), static_cast<DWORD>(bytes.size()), &done, &operation);
				if (!started)
				{
					if (::GetLastError() != ERROR_IO_PENDING)
						return false;
					if (::WaitForSingleObject(event.value, static_cast<DWORD>(remaining)) != WAIT_OBJECT_0)
					{
						::CancelIoEx(pipe, &operation);
						// OVERLAPPED and its event must outlive the cancellation completion.
						::GetOverlappedResult(pipe, &operation, &done, TRUE);
						return false;
					}
					if (!::GetOverlappedResult(pipe, &operation, &done, FALSE))
						return false;
				}
				if (!done || done > bytes.size())
					return false;
				bytes = bytes.subspan(done);
			}
			return true;
		}
	} // namespace detail

	bool install(peer_auth::state& state, const descriptor& pipe, std::uint32_t role,
		std::uint32_t transport_tag, std::string_view set_id)
	{
		auto bytes = request(role, transport_tag, set_id, pipe.child_nonce);
		if (!bytes)
			return false;
		const auto deadline = detail::clock::now() + std::chrono::seconds(2);
		if (!::WaitNamedPipeW(pipe.path.c_str(), 1000))
			return false;
		os_handle connection{::CreateFileW(pipe.path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
			OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr)};
		if (connection.value == INVALID_HANDLE_VALUE)
			return false;
		return exchange(state, *bytes, role, [&](std::span<std::uint8_t> part, bool writing)
			{
				return detail::transfer(connection.value, part, writing, deadline);
			});
	}

#elif defined(__linux__)
	namespace detail
	{
		bool ready(int pipe, short events, clock::time_point deadline)
		{
			for (;;)
			{
				const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
				if (remaining <= 0)
					return false;
				pollfd wait{pipe, events, 0};
				const int result = ::poll(&wait, 1, static_cast<int>(std::min<std::chrono::milliseconds::rep>(remaining, INT_MAX)));
				if (result < 0 && errno == EINTR)
					continue;
				return result > 0 && (wait.revents & events);
			}
		}

		bool transfer(int pipe, std::span<std::uint8_t> bytes, bool writing, clock::time_point deadline)
		{
			while (!bytes.empty())
			{
				if (!ready(pipe, writing ? POLLOUT : POLLIN, deadline))
					return false;
				const auto done = writing ? ::send(pipe, bytes.data(), bytes.size(), MSG_NOSIGNAL | MSG_DONTWAIT) :
				                            ::recv(pipe, bytes.data(), bytes.size(), MSG_DONTWAIT);
				if (done < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
					continue;
				if (done <= 0)
					return false;
				bytes = bytes.subspan(static_cast<std::size_t>(done));
			}
			return true;
		}
	} // namespace detail

	bool install(peer_auth::state& state, const descriptor& pipe, std::uint32_t role,
		std::uint32_t transport_tag, std::string_view set_id)
	{
		auto bytes = request(role, transport_tag, set_id, pipe.child_nonce);
		if (!bytes || pipe.path.empty() || pipe.path.size() >= sizeof(sockaddr_un{}.sun_path) ||
			pipe.path.find('\0') != std::string::npos)
			return false;
		const auto deadline = detail::clock::now() + std::chrono::seconds(2);
		os_handle connection{::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
		if (connection.value < 0)
			return false;
		sockaddr_un address{};
		address.sun_family = AF_UNIX;
		std::memcpy(address.sun_path, pipe.path.c_str(), pipe.path.size() + 1);
		if (::connect(connection.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0)
		{
			if (errno != EINPROGRESS || !detail::ready(connection.value, POLLOUT, deadline))
				return false;
			int error = 0;
			socklen_t length = sizeof(error);
			if (::getsockopt(connection.value, SOL_SOCKET, SO_ERROR, &error, &length) < 0 || error)
				return false;
		}
		// The inherited endpoint already contains the launcher's runtime directory and UUID.
		return exchange(state, *bytes, role, [&](std::span<std::uint8_t> part, bool writing)
			{
				return detail::transfer(connection.value, part, writing, deadline);
			});
	}
#else
	bool install(peer_auth::state&, const descriptor&, std::uint32_t, std::uint32_t, std::string_view)
	{
		return false;
	}
#endif
} // namespace pbd::peer_key_pipe
