#include "Emu/PBD/platform/windows/pbd_game_host_pipe.h"

#include <cstddef>
#include <string>

namespace pbd::game_host
{
	namespace
	{
		// Who may open the pipe: the user that this game and its launcher run as, and nobody else. Windows by itself lets every
		// account read a pipe, and a reader takes the only connection.
		class only_this_user
		{
			// The descriptor points at the list.
			alignas(TOKEN_USER) std::byte m_user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
			alignas(ACL) std::byte m_list[sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE]{};
			SECURITY_DESCRIPTOR m_descriptor{};
			SECURITY_ATTRIBUTES m_attributes{sizeof(SECURITY_ATTRIBUTES), &m_descriptor, FALSE};

		public:
			only_this_user() = default;
			only_this_user(const only_this_user&) = delete;
			only_this_user& operator=(const only_this_user&) = delete;
			// Null when Windows does not name the user.
			SECURITY_ATTRIBUTES* attributes()
			{
				os_handle token;
				DWORD size = 0;
				auto* const list = reinterpret_cast<ACL*>(m_list);
				const bool made = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value) &&
				                  GetTokenInformation(token.value, TokenUser, m_user, sizeof(m_user), &size) &&
				                  InitializeAcl(list, sizeof(m_list), ACL_REVISION) &&
				                  AddAccessAllowedAce(list, ACL_REVISION, GENERIC_ALL, reinterpret_cast<const TOKEN_USER*>(m_user)->User.Sid) &&
				                  InitializeSecurityDescriptor(&m_descriptor, SECURITY_DESCRIPTOR_REVISION) &&
				                  SetSecurityDescriptorDacl(&m_descriptor, TRUE, list, FALSE);
				return made ? &m_attributes : nullptr;
			}
		};
	} // namespace

	bool control_pipe::open(const wake_events& wait_for, std::function<void()> monitor_changed)
	{
		m_events = wait_for;
		m_monitor_changed = std::move(monitor_changed);
		only_this_user access;
		auto* const security = access.attributes();
		if (!security)
			return false;
		const auto name = L"\\\\.\\pipe\\PBD-game-control-" + std::to_wstring(GetCurrentProcessId());
		m_pipe.value = CreateNamedPipeW(name.c_str(),
			PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
			PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 128, 128, 0, security);
		return m_pipe.value != INVALID_HANDLE_VALUE;
	}

	// False when the time or the game ran out before the event.
	bool control_pipe::wait(HANDLE event, DWORD timeout)
	{
		const HANDLE waits[]{m_events.stop, m_events.launcher, event, m_events.monitor_changed};
		const auto deadline = GetTickCount64() + timeout;
		DWORD result;
		do
		{
			const auto now = GetTickCount64();
			const auto remaining =
				timeout == INFINITE ? INFINITE : static_cast<DWORD>(deadline > now ? deadline - now : 0);
			result = WaitForMultipleObjects(4, waits, FALSE, remaining);
			if (result == WAIT_OBJECT_0 + 3)
				m_monitor_changed();
		} while (result == WAIT_OBJECT_0 + 3);
		// Parent process exit is different from a delayed GUI; no heartbeat or healthy-load timeout kills the game.
		if (result == WAIT_OBJECT_0 + 1)
			TerminateProcess(GetCurrentProcess(), 0x50424402);
		return result == WAIT_OBJECT_0 + 2;
	}

	// Waits for a started operation. False when the time or the game ran out first; the operation is then cancelled.
	bool control_pipe::completed(OVERLAPPED& operation, DWORD timeout)
	{
		if (wait(operation.hEvent, timeout))
			return true;
		CancelIoEx(m_pipe.value, &operation);
		WaitForSingleObject(operation.hEvent, INFINITE);
		return false;
	}

	// Waits for the launcher without a time limit. False when there is no client to serve; the next one can connect after a
	// disconnect.
	bool control_pipe::connect(OVERLAPPED& operation)
	{
		ResetEvent(operation.hEvent);
		if (ConnectNamedPipe(m_pipe.value, &operation))
			return true;
		const auto error = GetLastError();
		if (error == ERROR_IO_PENDING)
			return completed(operation, INFINITE);
		if (error == ERROR_PIPE_CONNECTED)
			return true;
		// A client connected and left before this call.
		if (error == ERROR_NO_DATA)
			return false;
		if (!std::exchange(m_error_logged, true))
			game_host_log.error("The launcher's commands do not reach the game (error %u).", error);
		// Nothing was started, so this is a pause before the next try. The end of the game or its launcher cuts it short.
		wait(operation.hEvent, 1000);
		return false;
	}

	// Reads up to and with a line end, in as many pieces as it comes. False without one in 127 bytes or a second.
	bool control_pipe::read_message(OVERLAPPED& operation, std::string& message)
	{
		message.clear();
		const auto deadline = GetTickCount64() + 1000;
		while (message.size() < 127)
		{
			const auto now = GetTickCount64();
			if (now >= deadline)
				return false;
			char bytes[127];
			DWORD length = 0;
			ResetEvent(operation.hEvent);
			const bool started = ReadFile(m_pipe.value, bytes, static_cast<DWORD>(sizeof(bytes) - message.size()), nullptr, &operation) ||
			                     GetLastError() == ERROR_IO_PENDING;
			if (!started || !completed(operation, static_cast<DWORD>(deadline - now)) ||
				!GetOverlappedResult(m_pipe.value, &operation, &length, FALSE) || !length)
				return false;
			message.append(bytes, length);
			if (message.find('\n') != std::string::npos)
				return true;
		}
		return false;
	}

	bool control_pipe::write_message(OVERLAPPED& operation, std::string_view message)
	{
		// The pipe takes a whole answer or none of it: one never fills its buffer.
		DWORD written = 0;
		ResetEvent(operation.hEvent);
		const bool started = WriteFile(m_pipe.value, message.data(), static_cast<DWORD>(message.size()), nullptr, &operation) ||
		                     GetLastError() == ERROR_IO_PENDING;
		return started && completed(operation, 1000) && GetOverlappedResult(m_pipe.value, &operation, &written, FALSE) &&
		       written == message.size();
	}

	void control_pipe::serve(const std::function<std::string_view(std::string_view)>& answer)
	{
		const os_handle done{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
		if (!done.value)
		{
			game_host_log.error("The launcher's commands do not reach the game (error %u).", GetLastError());
			return;
		}
		while (WaitForSingleObject(m_events.stop, 0) == WAIT_TIMEOUT)
		{
			OVERLAPPED operation{};
			operation.hEvent = done.value;
			std::string message;
			// The client confirms receipt before disconnect; unread pipe output is otherwise discarded by Windows.
			if (connect(operation) && read_message(operation, message) && write_message(operation, answer(message)))
				read_message(operation, message);
			DisconnectNamedPipe(m_pipe.value);
		}
	}
} // namespace pbd::game_host
