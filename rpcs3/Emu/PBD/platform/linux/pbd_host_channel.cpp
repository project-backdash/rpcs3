#include "Emu/PBD/platform/linux/pbd_host_channel.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace pbd::game_host
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		bool clear_stale_socket(const std::string& name)
		{
			struct stat previous{};
			if (::lstat(name.c_str(), &previous) == 0)
				return S_ISSOCK(previous.st_mode) && previous.st_uid == ::geteuid() && ::unlink(name.c_str()) == 0;
			return errno == ENOENT;
		}
	} // namespace

	// Waits until `fd` has one of `events`. False once stop() was called, the peer hung up or `timeout` ms passed; a
	// negative timeout waits without limit, and a negative `fd` only for the time or stop().
	bool channel::wait(int fd, short events, int timeout)
	{
		const auto deadline = clock::now() + std::chrono::milliseconds(std::max(timeout, 0));
		for (;;)
		{
			if (launcher.ended())
			{
				// Match the host's fail-stop on Windows; no GUI heartbeat or load deadline ends a healthy game.
				::unlink(path.c_str());
				::_exit(2);
			}
			const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
			const int remaining = timeout < 0 ? -1 : static_cast<int>(std::max<std::int64_t>(left, 0));
			pollfd waits[]{{stop_event.value, POLLIN, 0}, {launcher.value, POLLIN, 0}, {fd, events, 0}};
			const int result = ::poll(waits, 3, remaining);
			if (result < 0)
			{
				if (errno == EINTR)
					continue;
				return false;
			}
			if (waits[0].revents)
				return false;
			if (waits[1].revents)
				continue;
			if (waits[2].revents & events)
				return true;
			if (waits[2].revents & (POLLERR | POLLHUP | POLLNVAL))
				return false;
			if (timeout >= 0 && clock::now() >= deadline)
				return false;
		}
	}

	bool channel::read_message(int fd, std::string& message)
	{
		message.clear();
		const auto deadline = clock::now() + std::chrono::seconds(1);
		while (message.size() < 127)
		{
			const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
			if (left <= 0 || !wait(fd, POLLIN, static_cast<int>(left)))
				return false;
			char bytes[128];
			const auto n = ::recv(fd, bytes, 127 - message.size(), 0);
			if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
				continue;
			if (n <= 0)
				return false;
			message.append(bytes, static_cast<std::size_t>(n));
			if (message.find('\n') != std::string::npos)
				return true;
		}
		return false;
	}

	bool channel::write_message(int fd, std::string_view message)
	{
		const auto deadline = clock::now() + std::chrono::seconds(1);
		while (!message.empty())
		{
			const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
			if (left <= 0 || !wait(fd, POLLOUT, static_cast<int>(left)))
				return false;
			const auto n = ::send(fd, message.data(), message.size(), MSG_NOSIGNAL);
			if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
				continue;
			if (n <= 0)
				return false;
			message.remove_prefix(static_cast<std::size_t>(n));
		}
		return true;
	}

	channel::~channel()
	{
		if (!path.empty())
			::unlink(path.c_str());
	}

	bool channel::open(std::uint32_t launcher_pid, const std::string& name)
	{
		if (!launcher.open(launcher_pid))
			return false;
		stop_event.value = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
		listener.value = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
		if (stop_event.value < 0 || listener.value < 0)
			return false;
		// The launcher chooses a private directory before spawning; child environment defaults never choose another endpoint.
		struct stat parent{};
		const auto directory = std::filesystem::path(name).parent_path();
		if (!directory.is_absolute() || ::lstat(directory.c_str(), &parent) || !S_ISDIR(parent.st_mode) ||
			parent.st_uid != ::geteuid() || (parent.st_mode & 0777) != 0700 || name.find('\0') != std::string::npos)
			return false;
		sockaddr_un address{};
		address.sun_family = AF_UNIX;
		auto staged = (directory / (".s" + std::to_string(::getpid()))).string();
		if (name.size() >= sizeof(address.sun_path) || staged.size() >= sizeof(address.sun_path) || staged == name)
			return false;
		std::memcpy(address.sun_path, staged.c_str(), staged.size() + 1);
		if (!clear_stale_socket(staged) || !clear_stale_socket(name))
			return false;
		auto published = name;
		if (::bind(listener.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)))
			return false;
		path.swap(staged);
		// The launcher starts its first exchange as soon as the final path appears.
		if (::chmod(path.c_str(), 0600) || ::listen(listener.value, 1) ||
			::renameat2(AT_FDCWD, path.c_str(), AT_FDCWD, published.c_str(), RENAME_NOREPLACE))
			return false;
		path.swap(published);
		return true;
	}

	void channel::stop()
	{
		// An interrupted write has not queued a wake; a full counter already has one pending.
		while (::eventfd_write(stop_event.value, 1) < 0 && errno == EINTR)
		{
		}
	}

	void channel::run(std::stop_token stop, const std::function<std::string_view(std::string_view)>& request, const std::function<void()>& acknowledged)
	{
		while (!stop.stop_requested() && wait(listener.value, POLLIN, -1))
		{
			const os_handle client(::accept4(listener.value, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK));
			if (client.value < 0)
			{
				// Without a free descriptor or memory the connection stays pending and poll would return at once, so this is a
				// pause before the next try. stop() and the launcher's end cut it short.
				if (errno != ECONNABORTED && errno != EAGAIN && errno != EINTR)
					wait(-1, 0, 1000);
				continue;
			}
			std::string bytes;
			if (!read_message(client.value, bytes))
				continue;
			const auto reply = request(bytes);
			if (write_message(client.value, reply) && read_message(client.value, bytes) && bytes == "ACK\n")
				acknowledged();
		}
	}
} // namespace pbd::game_host
