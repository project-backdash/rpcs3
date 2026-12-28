#include "pbd_test.h"
#ifdef __linux__
#include "Emu/PBD/platform/linux/pbd_host_channel.h"
#include "Emu/PBD/platform/pbd_os_handle.h"
#include <filesystem>
using pbd::test::check;

PBD_TEST(PbdHostChannel, VisibilityDistinguishesMinimizedFromHidden)
{
	auto* volatile response = &pbd::game_host::linux_visibility_response;
	check(response(true, false, false, true) == "NO READY MIN\n");
	check(response(false, false, false, true) == "NO MINIMIZED\n");
	check(response(true, false, false, false) == "NO READY\n");
	check(response(true, true, false, false) == "NO READY\n");
	check(response(true, true, true, false) == "OK\n");
	check(response(false, true, true, false) == "NO FRONT\n");
}
#endif
#ifdef __linux__
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <future>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <fcntl.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
	struct test_directory
	{
		std::string name = (std::filesystem::temp_directory_path() / "pbd-channel-XXXXXX").string();
		test_directory()
		{
			check(::mkdtemp(name.data()) != nullptr);
		}
		~test_directory()
		{
			::rmdir(name.c_str());
		}
	};

	std::string own_path()
	{
		static const test_directory directory;
		return directory.name + "/game-" + std::to_string(::getpid()) + ".sock";
	}
	struct owned_path
	{
		std::string name = own_path();
		bool created = false;
		~owned_path()
		{
			if (created)
				::unlink(name.c_str());
		}
	};

	struct running_channel
	{
		pbd::game_host::channel channel;
		std::jthread worker;
		~running_channel()
		{
			channel.stop();
			worker.request_stop();
			if (worker.joinable())
				worker.join();
		}
	};

	struct client_socket
	{
		int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		~client_socket()
		{
			if (fd >= 0)
				::close(fd);
		}
		bool connect()
		{
			const auto name = own_path();
			sockaddr_un address{};
			address.sun_family = AF_UNIX;
			if (name.size() >= sizeof(address.sun_path))
				return false;
			std::memcpy(address.sun_path, name.c_str(), name.size() + 1);
			return fd >= 0 && ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
		}
	};
} // namespace

PBD_TEST(PbdOsHandle, HasOneOwner)
{
	static_assert(!std::is_copy_constructible_v<pbd::os_handle> && !std::is_copy_assignable_v<pbd::os_handle>);
	const auto open = [](int fd)
	{
		return ::fcntl(fd, F_GETFD) >= 0;
	};
	int ends[2]{-1, -1};
	check(::pipe2(ends, O_CLOEXEC) == 0);
	pbd::os_handle read(ends[0]);
	{
		pbd::os_handle write(ends[1]);
		pbd::os_handle taken(std::move(write));
		check(taken.value == ends[1] && write.value == -1);
		read = std::move(taken);
		check(!open(ends[0]) && read.value == ends[1], "the handle that was replaced is closed");
	}
	check(open(ends[1]), "an owner that gave its handle away does not close it");
	read = pbd::os_handle();
	check(!open(ends[1]));
}

PBD_TEST(PbdHostChannel, CreatesPrivateSocketAndUnlinksOnClose)
{
	const auto name = own_path();
	{
		pbd::game_host::channel channel;
		check(channel.open(::getpid(), own_path()));
		struct stat info{};
		check(::lstat(name.c_str(), &info) == 0 && S_ISSOCK(info.st_mode) && (info.st_mode & 0777) == 0600);
	}
	struct stat info{};
	check(::lstat(name.c_str(), &info) < 0 && errno == ENOENT);
}

PBD_TEST(PbdHostChannel, PublishesTheGameSocketAfterItListens)
{
	const auto name = std::filesystem::path(own_path());
	const auto filename = name.filename();
	const int events = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	check(events >= 0);
	const int watch = ::inotify_add_watch(events, name.parent_path().c_str(), IN_CREATE | IN_MOVED_TO);
	pbd::game_host::channel channel;
	const bool opened = watch >= 0 && channel.open(::getpid(), name.string());
	alignas(inotify_event) char bytes[1024];
	const auto size = ::read(events, bytes, sizeof(bytes));
	::close(events);
	check(opened && size > 0);
	for (ssize_t offset = 0; offset < size;)
	{
		const auto& event = *reinterpret_cast<const inotify_event*>(bytes + offset);
		if (event.len && filename == event.name)
		{
			check(event.mask & IN_MOVED_TO, "The final path appeared during bind, before listen");
			client_socket client;
			check(client.connect());
			return;
		}
		offset += sizeof(event) + event.len;
	}
	check(false, "The final path was never published");
}

PBD_TEST(PbdHostChannel, ReplacesAStaleSocket)
{
	owned_path path;
	{
		client_socket stale;
		sockaddr_un address{};
		address.sun_family = AF_UNIX;
		check(path.name.size() < sizeof(address.sun_path));
		std::memcpy(address.sun_path, path.name.c_str(), path.name.size() + 1);
		path.created = stale.fd >= 0 && ::bind(stale.fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
		check(path.created);
	}
	pbd::game_host::channel channel;
	check(channel.open(::getpid(), own_path()));
	client_socket client;
	check(client.connect());
}

PBD_TEST(PbdHostChannel, KeepsANonSocketFileAtTheEndpoint)
{
	owned_path path;
	const int fd = ::open(path.name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	path.created = fd >= 0;
	if (fd >= 0)
		::close(fd);
	check(path.created);
	pbd::game_host::channel channel;
	check(!channel.open(::getpid(), own_path()));
	struct stat info{};
	check(::lstat(path.name.c_str(), &info) == 0 && S_ISREG(info.st_mode));
}

PBD_TEST(PbdHostChannel, StopsAnIdleListener)
{
	using namespace std::chrono_literals;
	std::promise<void> started, ended;
	running_channel server;
	check(server.channel.open(::getpid(), own_path()));
	server.worker = std::jthread([&](std::stop_token stop)
		{
			started.set_value();
			server.channel.run(stop, [](std::string_view)
				{
					return "ERR\n";
				},
				[] {});
			ended.set_value();
		});
	check(started.get_future().wait_for(1s) == std::future_status::ready);
	server.channel.stop();
	check(ended.get_future().wait_for(1s) == std::future_status::ready);
}

namespace
{
	// This process can open no more descriptors while this lives.
	struct no_free_descriptor
	{
		rlimit before{};
		no_free_descriptor()
		{
			const int next = ::fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 0);
			check(next >= 0 && ::close(next) == 0 && ::getrlimit(RLIMIT_NOFILE, &before) == 0);
			const rlimit none{static_cast<rlim_t>(next), before.rlim_max};
			check(::setrlimit(RLIMIT_NOFILE, &none) == 0);
		}
		~no_free_descriptor()
		{
			::setrlimit(RLIMIT_NOFILE, &before);
		}
	};
} // namespace

PBD_TEST(PbdHostChannel, RestsWhileItCannotAcceptAndAnswersLater)
{
	using namespace std::chrono_literals;
	running_channel server;
	check(server.channel.open(::getpid(), own_path()));
	client_socket client;
	server.worker = std::jthread([&](std::stop_token stop)
		{
			server.channel.run(stop, [](std::string_view)
				{
					return "OK\n";
				},
				[] {});
		});
	clockid_t clock{};
	check(::pthread_getcpuclockid(server.worker.native_handle(), &clock) == 0);
	const auto worked = [&]
	{
		timespec time{};
		check(::clock_gettime(clock, &time) == 0);
		return std::chrono::seconds(time.tv_sec) + std::chrono::nanoseconds(time.tv_nsec);
	};
	{
		const no_free_descriptor full;
		check(client.connect() && ::send(client.fd, "PBD1 42 visible\n", 16, MSG_NOSIGNAL) == 16);
		const auto before = worked();
		std::this_thread::sleep_for(300ms);
		check(worked() - before < 100ms, "a connection that cannot be accepted does not keep the thread busy");
	}
	pollfd input{client.fd, POLLIN, 0};
	check(::poll(&input, 1, 5000) == 1, "the pending connection is answered once a descriptor is free");
	char reply[16]{};
	check(::recv(client.fd, reply, sizeof(reply), 0) == 3 && std::string_view(reply, 3) == "OK\n");
	check(::send(client.fd, "ACK\n", 4, MSG_NOSIGNAL) == 4);
}

PBD_TEST(PbdHostChannel, CollectsStreamFragmentsBeforeAnswering)
{
	running_channel server;
	check(server.channel.open(::getpid(), own_path()));
	server.worker = std::jthread([&](std::stop_token stop)
		{
			server.channel.run(stop, [](std::string_view request)
				{
					return request == "PBD1 42 visible\n" ? "OK\n" : "ERR\n";
				},
				[] {});
		});
	client_socket client;
	check(client.connect());
	check(::send(client.fd, "PBD1 42 ", 8, MSG_NOSIGNAL) == 8);
	pollfd input{client.fd, POLLIN, 0};
	check(::poll(&input, 1, 20) == 0);
	check(::send(client.fd, "visible\n", 8, MSG_NOSIGNAL) == 8);
	check(::poll(&input, 1, 1000) == 1);
	char reply[16]{};
	check(::recv(client.fd, reply, sizeof(reply), 0) == 3);
	check(std::string_view(reply, 3) == "OK\n");
	check(::send(client.fd, "ACK\n", 4, MSG_NOSIGNAL) == 4);
}

PBD_TEST(PbdProcessWatch, ObservesExitWithoutDependingOnTheGui)
{
	const auto child = ::fork();
	check(child >= 0);
	if (child == 0)
	{
		::pause();
		::_exit(0);
	}
	pbd::process_watch watch;
	const bool opened = watch.open(child);
	const bool pinned = watch.value >= 0;
	const bool alive = opened && !watch.ended();
	::kill(child, SIGKILL);
	int status = 0;
	::waitpid(child, &status, 0);
	check(opened && pinned && alive && watch.ended());
}
#endif
