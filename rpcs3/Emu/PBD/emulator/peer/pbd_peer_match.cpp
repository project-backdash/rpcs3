#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"

#if defined(_WIN32) || defined(__linux__)
namespace pbd::session_runtime
{
	void peer_state::link_state::release_transport() noexcept
	{
		std::lock_guard socket_lock(socket_mutex);
		relay_socket.close();
		relay_local_port = 0;
		if (socket_handle != ~u64{0})
		{
			pbd::socket::close(static_cast<pbd::socket::handle>(socket_handle));
			socket_handle = ~u64{0};
		}
		if (socket_started)
		{
			pbd::socket::cleanup();
			socket_started = false;
		}
	}
} // namespace pbd::session_runtime
#endif
