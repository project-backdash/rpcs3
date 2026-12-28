// The mouse and the keyboard of the game window, handed to the game as Qt events.
#include "Emu/PBD/platform/windows/pbd_game_host_window.h"
#include "Emu/PBD/platform/display/pbd_presentation_journal.h"

#include <QChar>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <QWheelEvent>

#include <algorithm>

#include <windowsx.h>

namespace pbd::game_host
{
	namespace
	{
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

	void windows_host::pointer(HWND child, UINT message, WPARAM key, LPARAM value)
	{
		POINT point{GET_X_LPARAM(value), GET_Y_LPARAM(value)};
		if (message == WM_MOUSEWHEEL)
			ScreenToClient(child, &point);
		const double scale = std::max(GetDpiForWindow(child), 96u) / 96.;
		const QPointF local(point.x / scale, point.y / scale);
		POINT global = point;
		ClientToScreen(child, &global);
		const QPointF screen_point(global.x / scale, global.y / scale);
		Qt::MouseButtons buttons{};
		if (key & MK_LBUTTON)
			buttons |= Qt::LeftButton;
		if (key & MK_RBUTTON)
			buttons |= Qt::RightButton;
		if (key & MK_MBUTTON)
			buttons |= Qt::MiddleButton;
		const auto button = (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK) ?
		                        Qt::LeftButton :
		                    (message == WM_RBUTTONDOWN || message == WM_RBUTTONUP || message == WM_RBUTTONDBLCLK) ?
		                        Qt::RightButton :
		                    (message == WM_MBUTTONDOWN || message == WM_MBUTTONUP || message == WM_MBUTTONDBLCLK) ?
		                        Qt::MiddleButton :
		                        Qt::NoButton;
		if (message == WM_MOUSEWHEEL)
			post(new QWheelEvent(local, screen_point, QPoint(), QPoint(0, GET_WHEEL_DELTA_WPARAM(key)), buttons,
				modifiers(), Qt::NoScrollPhase, false));
		else
		{
			const auto type =
				message == WM_MOUSEMOVE ? QEvent::MouseMove :
				(message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP) ?
										  QEvent::MouseButtonRelease :
				(message == WM_LBUTTONDBLCLK || message == WM_RBUTTONDBLCLK || message == WM_MBUTTONDBLCLK) ?
										  QEvent::MouseButtonDblClick :
										  QEvent::MouseButtonPress;
			post(new QMouseEvent(type, local, screen_point, button, buttons, modifiers()));
		}
	}
	void windows_host::keyboard(HWND child, UINT message, WPARAM key, LPARAM value)
	{
		const bool pressed = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
		const auto held = modifiers();
		if (escape_key(key == VK_F11, held.testFlag(Qt::ShiftModifier),
				held.testFlag(Qt::ControlModifier) || held.testFlag(Qt::AltModifier) || held.testFlag(Qt::MetaModifier)))
		{
			if (pressed && !(value & (1 << 30)))
				player_escape(child);
			return;
		}
		if (fullscreen_key(key == VK_F11, held != Qt::NoModifier))
		{
			// A Steam window has its own full screen; an owned window follows the launcher's.
			if (pressed && !(value & (1 << 30)))
				if (mode.load() == window_mode::separate)
					command(child, control::toggle_fullscreen);
				else
					tell_launcher(notice_toggle);
			return;
		}
		if (key == VK_F4 && (value & (1 << 29)))
		{
			if (pressed)
				PostMessageW(child, control_message, request.token, static_cast<LPARAM>(control::close));
			return;
		}
		post_key(message, key, value, modifiers());
	}
	// One key for the game as a Qt key event, from the window's messages or from the raw keyboard thread.
	void windows_host::post_key(UINT message, WPARAM key, LPARAM value, Qt::KeyboardModifiers mods)
	{
		const bool pressed = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
		if ((key >= VK_NUMPAD0 && key <= VK_DIVIDE) || (key == VK_RETURN && (value & (1 << 24))))
			mods |= Qt::KeypadModifier;
		const auto scan = static_cast<quint32>((value >> 16) & 0xff) | ((value & (1 << 24)) ? 0x100 : 0);
		post(new QKeyEvent(pressed ? QEvent::KeyPress : QEvent::KeyRelease, qt_key(key, value), mods, scan,
			static_cast<quint32>(key), static_cast<quint32>(mods), QString(), pressed && (value & (1 << 30)), 1));
	}
	// The game takes keys only while its window is shown, has the keyboard focus and is in the foreground.
	void windows_host::start_raw_keys()
	{
		raw_keys->route(
			[this](const raw_keyboard::key_message& key, const raw_keyboard::modifiers& held)
			{
				post_key(key.message, key.vkey, static_cast<LPARAM>(key.lparam), modifiers(held));
			},
			[this]()
			{
				return displayed.load() && has_focus.load() && game_root_foreground();
			},
			[]()
			{
				game_host_log.warning("Another handler took the raw keyboard; the game reads keys from its window again.");
				pbd::presentation::journal::get().keyboard(false);
			});
		if (raw_keys->active())
			game_host_log.notice("The game reads the keyboard as raw input on its own thread.");
		else
			game_host_log.warning("The raw keyboard could not be registered; the game reads keys from its window.");
	}
} // namespace pbd::game_host
