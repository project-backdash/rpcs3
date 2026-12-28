#pragma once
#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/platform/pbd_os_handle.h"
#include <cerrno>
#include <climits>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace pbd::peer_key_pipe
{
	namespace detail
	{
		using clock = std::chrono::steady_clock;

		bool ready(int pipe, short events, clock::time_point deadline);

		bool transfer(int pipe, std::span<std::uint8_t> bytes, bool writing, clock::time_point deadline);
	} // namespace detail

} // namespace pbd::peer_key_pipe
