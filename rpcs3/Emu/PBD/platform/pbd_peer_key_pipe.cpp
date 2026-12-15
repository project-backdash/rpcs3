#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/util/pbd_platform.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#elif defined(__linux__)
#include "linux/pbd_peer_key_transport.h"
#include <cerrno>
#include <climits>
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
#ifdef _WIN32
	std::optional<descriptor> inherited_descriptor()
	{
		const auto path = configuration::current().find_wide("PBD_PEER_AUTH_PIPE");
		const auto secret = configuration::current().find_wide("PBD_PEER_AUTH_NONCE");
		const auto set_id = configuration::current().find_wide("PBD_PEER_AUTH_SET_ID");
		if (!path || !secret || !set_id)
			return {};
		const std::wstring_view pipe(path), hex(secret), id(set_id);
		constexpr std::wstring_view prefix = L"\\\\.\\pipe\\pbd-peer-key-";
		if (!pipe.starts_with(prefix) || pipe.size() != prefix.size() + 36 || hex.size() != 64 || id.empty() || id.size() > 64)
			return {};
		descriptor result{std::wstring(pipe), {}, {}};
		if (!pbd::json::parse_lower_hex(hex, result.child_nonce))
			return {};
		for (const auto c : id)
		{
			if (c < 0x21 || c > 0x7e)
				return {};
			result.initial_set_id += static_cast<char>(c);
		}
		return result;
	}

	namespace detail
	{
		struct handle
		{
			HANDLE value;
			~handle()
			{
				if (value != INVALID_HANDLE_VALUE && value)
					::CloseHandle(value);
			}
		};
		using clock = std::chrono::steady_clock;
		inline bool transfer(HANDLE pipe, std::span<std::uint8_t> bytes, bool writing, clock::time_point deadline)
		{
			while (!bytes.empty())
			{
				const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
				if (remaining <= 0)
					return false;
				handle event{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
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

	// The key is consumed directly into the epoch state; no caller or file receives its printable representation.
	bool install(peer_auth::state& state, const descriptor& pipe, std::uint32_t role,
		std::uint32_t transport_tag, std::string_view set_id)
	{
		auto bytes = request(role, transport_tag, set_id, pipe.child_nonce);
		if (!bytes)
			return false;
		const auto deadline = detail::clock::now() + std::chrono::seconds(2);
		if (!::WaitNamedPipeW(pipe.path.c_str(), 1000))
			return false;
		detail::handle connection{::CreateFileW(pipe.path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
			OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr)};
		if (connection.value == INVALID_HANDLE_VALUE || !detail::transfer(connection.value, *bytes, true, deadline))
			return false;
		response_bytes response{};
		const bool complete = detail::transfer(connection.value, response, false, deadline);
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
		return complete_install(state, detail::transfer(connection.value, ack, true, deadline));
	}

#elif defined(__linux__)
#include "linux/pbd_peer_key_pipe.inc"
#else
	std::optional<descriptor> inherited_descriptor()
	{
		return {};
	}
	bool install(peer_auth::state&, const descriptor&, std::uint32_t, std::uint32_t, std::string_view)
	{
		return false;
	}
#endif
} // namespace pbd::peer_key_pipe
