#pragma once

// Private Windows contract and event conversion helpers for pbd_game_host.cpp.
namespace pbd::game_host
{
#ifdef _WIN32
	namespace
	{
		constexpr UINT host_message = WM_APP + 0x42;
		constexpr UINT control_message = WM_APP + 0x43;
		// What a host_message tells the launcher, in its low byte; a notice about this game carries its process id above it.
		enum host_notice : LPARAM
		{
			notice_hosted = 1, // the game draws in the launcher's window
			notice_toggle = 2, // the player pressed the menu key
			notice_returned_with_focus = 3, // the game gave the window up and handed back the foreground
			notice_frame_shown = 4, // the game's first frame is on screen
			notice_standalone = 5, // the game runs in its own window
			notice_returned = 6, // the game gave the window up without the foreground
			notice_frame_notices = 7, // this game announces its first frame
			notice_closing = 8, // the game is ending itself
			notice_own_window = 9, // the game moved to its own window over the launcher
			notice_player_escape = 10, // Shift+F11 in a game already in its own window
		};
		inline LPARAM game_notice(host_notice notice)
		{
			return (static_cast<LPARAM>(GetCurrentProcessId()) << 8) | notice;
		}
		const int geometry_event = QEvent::registerEventType();
		const int recovery_event = QEvent::registerEventType();

		struct handle
		{
			HANDLE value = nullptr;
			~handle()
			{
				if (value && value != INVALID_HANDLE_VALUE)
					CloseHandle(value);
			}
		};
		struct geometry_change : QEvent
		{
			QSize size;
			explicit geometry_change(QSize logical) : QEvent(static_cast<Type>(geometry_event)), size(logical) {}
		};
		bool foreground_within(HWND parent)
		{
			const auto foreground = GetForegroundWindow();
			return foreground && GetAncestor(foreground, GA_ROOT) == parent;
		}
		// Windows gives a background process only a flashing taskbar button when it asks for the foreground. A thread that
		// shares input with the window in front for the call may take it, as an input the player made there would allow.
		// That thread must own no window. The game's window thread shares the launcher's input; a launcher activated inside
		// the front app's input is told that app's window lost the activation, and Chromium then makes its full-screen
		// window a pixel shorter and stops marking it full screen, so the taskbar stays over the game. An activation from
		// another input, as by Alt+Tab, names no such window. It also puts the window at the top of the z-order.
		bool bring_to_front(HWND root)
		{
			bool done = false;
			const auto take = [root, &done]
			{
				// AttachThreadInput needs a message queue on both threads; this call creates the new thread's.
				MSG queue{};
				PeekMessageW(&queue, nullptr, 0, 0, PM_NOREMOVE);
				const auto front = GetForegroundWindow();
				const DWORD front_thread = front ? GetWindowThreadProcessId(front, nullptr) : 0;
				const DWORD own = GetCurrentThreadId();
				const bool attached = front_thread && AttachThreadInput(own, front_thread, TRUE);
				done = SetForegroundWindow(root) != FALSE;
				if (attached)
					AttachThreadInput(own, front_thread, FALSE);
			};
			std::jthread helper;
			try
			{
				helper = std::jthread(take);
			}
			catch (const std::system_error&)
			{
				// No thread could start: the game stays behind, as when Windows refuses the foreground.
				return false;
			}
			// The caller owns windows: while it waits it handles the messages other threads send them, as a thread blocked in
			// SendMessage does, so no sender waiting on it can hang. Posted messages stay queued for its message loop.
			const HANDLE finished = helper.native_handle();
			MSG sent{};
			while (MsgWaitForMultipleObjects(1, &finished, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
				PeekMessageW(&sent, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
			helper.join();
			return done;
		}
		HWND read_contract(DWORD& pid, WPARAM& token, bool& hosted, bool& painted_return, bool& external_overlay, bool& popup,
			bool& force_hidden)
		{
			const QByteArray bytes(pbd::session_mode::game_host_text());
			if (bytes.isEmpty())
				return nullptr;
			QJsonParseError error{};
			const auto object = QJsonDocument::fromJson(bytes, &error).object();
			bool valid_handle = false;
			const auto hwnd = object["hwnd"].toString().toULongLong(&valid_handle);
			const auto process = object["pid"].toInteger();
			const auto secret = object["token"].toInteger();
			const auto presentation = object["presentation"].toString("hosted");
			const auto mode = object["displayMode"].toString("windowed");
			const auto surface = object["surface"].toString("child");
			if (error.error != QJsonParseError::NoError || object["schema"] != "pbd-game-host-1" || !valid_handle ||
				!hwnd || process <= 0 || process > MAXDWORD || secret <= 0 || secret > INT_MAX ||
				(presentation != "hosted" && presentation != "standalone") ||
				(mode != "fullscreen" && mode != "borderless" && mode != "windowed"))
				throw std::runtime_error("The PROJECT BACKDASH game window could not be opened. Restart the launcher.");
			pid = static_cast<DWORD>(process);
			token = static_cast<WPARAM>(secret);
			hosted = presentation == "hosted";
			painted_return = object["paintedReturn"].toBool(false);
			external_overlay = object["externalOverlay"].toBool(false) && hosted;
			// Windowed mode draws in a window the launcher owns: a child window there can be composed under the launcher's
			// page on PCs whose rendering GPU drives the screen. A Steam launch keeps its own unowned window. A surface this
			// build does not know, from a newer launcher, draws as a child window, as before the field existed.
			if (surface != "child" && surface != "popup")
				game_host_log.warning("The launcher asked for an unknown game surface '%s'; the game draws in the launcher window.",
					surface.left(32).toStdString());
			popup = surface == "popup" && hosted && !external_overlay;
			// A hardware test of the move into the game window: every on-screen check finds the picture missing.
			force_hidden = object["screenCheck"].toString() == "hidden";
			const auto parent = reinterpret_cast<HWND>(hwnd);
			DWORD actual = 0, parent_session = 0, game_session = 0;
			GetWindowThreadProcessId(parent, &actual);
			if (actual != pid || pid == GetCurrentProcessId() || GetAncestor(parent, GA_ROOT) != parent ||
				!ProcessIdToSessionId(pid, &parent_session) ||
				!ProcessIdToSessionId(GetCurrentProcessId(), &game_session) || parent_session != game_session)
				throw std::runtime_error(
					"The PROJECT BACKDASH launcher window is no longer available. Restart the launcher.");
			return parent;
		}
		Qt::KeyboardModifiers modifiers()
		{
			Qt::KeyboardModifiers value{};
			if (GetKeyState(VK_SHIFT) & 0x8000)
				value |= Qt::ShiftModifier;
			if (GetKeyState(VK_CONTROL) & 0x8000)
				value |= Qt::ControlModifier;
			if (GetKeyState(VK_MENU) & 0x8000)
				value |= Qt::AltModifier;
			if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000)
				value |= Qt::MetaModifier;
			return value;
		}
		Qt::KeyboardModifiers modifiers(const raw_keyboard::modifiers& held)
		{
			return (held.shift ? Qt::ShiftModifier : Qt::NoModifier) | (held.control ? Qt::ControlModifier : Qt::NoModifier) |
			       (held.alt ? Qt::AltModifier : Qt::NoModifier) | (held.meta ? Qt::MetaModifier : Qt::NoModifier);
		}
		// The layout the player types with is the foreground window's: the raw keyboard thread never holds the keyboard
		// focus, so its own layout need not be the one in use.
		HKL foreground_layout()
		{
			return GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
		}
		int qt_key(WPARAM key, LPARAM flags)
		{
			if (key >= '0' && key <= 'Z')
				return static_cast<int>(key);
			if (key >= VK_F1 && key <= VK_F24)
				return Qt::Key_F1 + static_cast<int>(key - VK_F1);
			if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9)
				return Qt::Key_0 + static_cast<int>(key - VK_NUMPAD0);
			switch (key)
			{
			case VK_RETURN: return flags & (1 << 24) ? Qt::Key_Enter : Qt::Key_Return;
			case VK_ESCAPE: return Qt::Key_Escape;
			case VK_BACK: return Qt::Key_Backspace;
			case VK_TAB: return Qt::Key_Tab;
			case VK_SPACE: return Qt::Key_Space;
			case VK_LEFT: return Qt::Key_Left;
			case VK_RIGHT: return Qt::Key_Right;
			case VK_UP: return Qt::Key_Up;
			case VK_DOWN: return Qt::Key_Down;
			case VK_HOME: return Qt::Key_Home;
			case VK_END: return Qt::Key_End;
			case VK_PRIOR: return Qt::Key_PageUp;
			case VK_NEXT: return Qt::Key_PageDown;
			case VK_INSERT: return Qt::Key_Insert;
			case VK_DELETE: return Qt::Key_Delete;
			case VK_SHIFT: return Qt::Key_Shift;
			case VK_CONTROL: return Qt::Key_Control;
			case VK_MENU: return Qt::Key_Alt;
			case VK_MULTIPLY: return Qt::Key_Asterisk;
			case VK_ADD: return Qt::Key_Plus;
			case VK_SUBTRACT: return Qt::Key_Minus;
			case VK_DECIMAL: return Qt::Key_Period;
			case VK_DIVIDE: return Qt::Key_Slash;
			default:
			{
				// A character key is named by its unshifted character, upper-cased as Qt's own key mapper names it: the
				// Brazilian ABNT2 key gives 'ç' and a binding names it Qt::Key_Ccedilla. The top bit marks a dead key.
				const UINT character = MapVirtualKeyExW(static_cast<UINT>(key), MAPVK_VK_TO_CHAR, foreground_layout()) & 0x7fffffff;
				return static_cast<int>(QChar(static_cast<char16_t>(character)).toUpper().unicode());
			}
			}
		}
	} // namespace

#endif
} // namespace pbd::game_host
