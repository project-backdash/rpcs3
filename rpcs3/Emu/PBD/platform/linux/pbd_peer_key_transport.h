#pragma once
#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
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
		struct handle
		{
			int value;
			~handle()
			{
				if (value >= 0)
					::close(value);
			}
		};
		using clock = std::chrono::steady_clock;

		inline bool ready(int pipe, short events, clock::time_point deadline)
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

		inline bool transfer(int pipe, std::span<std::uint8_t> bytes, bool writing, clock::time_point deadline)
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

		inline bool exchange(peer_auth::state& state, int connection, request_bytes& bytes, std::uint32_t role,
			clock::time_point deadline)
		{
			if (!transfer(connection, bytes, true, deadline))
				return false;
			response_bytes response{};
			const bool complete = transfer(connection, response, false, deadline);
			auto secret = complete ? read_response(response) : std::nullopt;
			mbedtls_zeroize(response.data(), response.size());
			if (!secret)
				return false;
			const bool installed = state.install(*secret, role);
			mbedtls_zeroize(secret->data(), secret->size());
			if (!installed)
				return false;
			ack_bytes ack{};
			std::copy(magic.begin(), magic.end(), ack.begin());
			peer_auth::detail::store(std::span(ack), 8, std::uint32_t{1});
			peer_auth::detail::store(std::span(ack), 12, std::uint32_t{2});
			return complete_install(state, transfer(connection, ack, true, deadline));
		}
	} // namespace detail

} // namespace pbd::peer_key_pipe
