#include "Emu/PBD/platform/windows/pbd_game_host_window.h"
#include "Emu/PBD/platform/windows/pbd_game_host_shell.h"
#include "Emu/PBD/platform/windows/pbd_game_host_visibility.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/platform/display/pbd_presentation_journal.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "util/atomic.hpp"
#include "Utilities/StrFmt.h"

#include <QCoreApplication>
#include <QFocusEvent>
#include <QSize>

#include <algorithm>
#include <stdexcept>
#include <system_error>
#include <utility>

extern atomic_t<bool> g_game_window_focused;

namespace pbd::game_host
{
	namespace
	{
		// The surface refresh (refresh_surface), in milliseconds: when it is due, how long the window stays a pixel
		// shorter, and how long the screen check leaves the rebuilt surface alone.
		constexpr ULONGLONG refresh_after_first_frame = 500, refresh_after_show = 300, refresh_shrunk_for = 120, refresh_settles_for = 150;

		LPARAM game_notice(host_notice notice)
		{
			return (static_cast<LPARAM>(GetCurrentProcessId()) << 8) | notice;
		}

		const int geometry_event = QEvent::registerEventType();
		const int recovery_event = QEvent::registerEventType();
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

		// Puts a top-level game window over the launcher's client area. Returns the place it has when it is not full screen.
		RECT place_overlay_surface(HWND surface, HWND launcher)
		{
			RECT bounds{};
			GetClientRect(launcher, &bounds);
			POINT origin{};
			ClientToScreen(launcher, &origin);
			const auto width = std::max(bounds.right, 1L), height = std::max(bounds.bottom, 1L);
			SetWindowPos(surface, nullptr, origin.x, origin.y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
			return {origin.x, origin.y, origin.x + std::min(width, 1280L), origin.y + std::min(height, 720L)};
		}

		void log_overlay_surface(HWND surface)
		{
			DWORD render_pid = 0, root_pid = 0;
			GetWindowThreadProcessId(surface, &render_pid);
			GetWindowThreadProcessId(GetAncestor(surface, GA_ROOT), &root_pid);
			game_host_log.notice("Steam launch: process %u, render owner %u, root owner %u, overlay renderer DLL %s",
				GetCurrentProcessId(), render_pid, root_pid, GetModuleHandleW(L"gameoverlayrenderer64.dll") ? "loaded" : "not loaded");
		}
	} // namespace

	std::unique_ptr<window_host> make_window_host(QWindow& game)
	{
		return std::make_unique<windows_host>(game);
	}

	windows_host::windows_host(QWindow& target) : game(target), request(read_launcher_request())
	{
		if (!request.parent)
			return;
		launcher_thread = GetWindowThreadProcessId(request.parent, nullptr);
		if (request.force_hidden)
			game_host_log.warning("The launcher asked for screenCheck \"hidden\": every on-screen check finds the game picture missing.");
		qt_window = reinterpret_cast<HWND>(game.winId());
		if (request.hosted && !exclude_from_shell(qt_window))
			throw std::runtime_error("The hidden game input window could not be configured.");
		launcher.value = OpenProcess(SYNCHRONIZE, FALSE, request.launcher_pid);
		stop_event.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		monitor_changed.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		page_ready.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		const auto follow_monitor = [this]
		{
			update_rate();
		};
		const bool events = launcher.value && stop_event.value && monitor_changed.value && page_ready.value;
		if (!events || !pipe.open({stop_event.value, launcher.value, monitor_changed.value}, follow_monitor))
			throw std::runtime_error("The game could not start safely. Restart the launcher.");
		if (request.hosted)
			start_window();
		// For the run summary: where the game is drawn and how its keys arrive.
		pbd::presentation::journal::get().hosted(request.hosted && mode.load() == window_mode::in_launcher);
		pbd::presentation::journal::get().keyboard(raw_keys_active());
		control_thread = std::jthread(
			[this]
			{
				update_rate();
				pipe.serve([this](std::string_view text)
					{
						return answer(text);
					});
			});
		if (!request.hosted)
			tell_launcher(game_notice(notice_standalone));
	}
	void windows_host::start_window()
	{
		raw_keys = raw_keyboard::shared_sink();
		// Only this small message thread joins the launcher queue; Qt, rendering and disk work stay on other threads.
		std::promise<HWND> ready;
		auto result = ready.get_future();
		window_thread = std::jthread(
			[this, ready = std::move(ready)](std::stop_token stop) mutable
			{
				run_window(ready, stop);
			});
		if (!result.get())
			throw std::runtime_error("The game could not join the launcher window.");
		// An external overlay must receive the window's keyboard messages before the game does.
		if (mode.load() != window_mode::separate)
			start_raw_keys();
	}
	windows_host::~windows_host()
	{
		if (!request.parent)
			return;
		closing.store(true);
		SetEvent(stop_event.value);
		if (control_thread.joinable())
			control_thread.join();
		window_thread.request_stop();
		if (window_thread.joinable())
			window_thread.join();
		// After the window thread, whose focus changes release keys through it.
		if (raw_keys)
			raw_keys->route({}, {}, {});
		raw_keys.reset();
	}
	void windows_host::tell_launcher(LPARAM notice) const
	{
		PostMessageW(request.parent, host_message, request.token, notice);
	}
	bool windows_host::focused() const
	{
		return native_handle() && has_focus.load();
	}
	bool windows_host::fullscreen() const
	{
		if (!configured())
			return false;
		MONITORINFO monitor{sizeof(monitor)};
		RECT bounds{};
		// A window inside or owned by the launcher is full screen when the launcher is.
		const auto target = mode.load() == window_mode::separate ? render_window.load() : request.parent;
		return GetWindowRect(target, &bounds) &&
		       GetMonitorInfoW(MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST), &monitor) &&
		       EqualRect(&bounds, &monitor.rcMonitor);
	}
	bool windows_host::visible() const
	{
		if (!configured() || !displayed.load())
			return false;
		if (pbd::held_presentation::output().active())
		{
			const auto child = render_window.load();
			const auto top = mode.load() == window_mode::separate ? child : request.parent;
			return child && IsWindowVisible(child) && !IsIconic(top);
		}
		return true;
	}
	display_rate::sample windows_host::refresh_rate() const
	{
		if (!managed())
			return {};
		return rate.read();
	}
	void windows_host::show_loading()
	{
		if (configured())
			game.hide();
	}
	void windows_host::toggle_fullscreen()
	{
		if (!configured())
			return;
		if (mode.load() == window_mode::separate)
			PostMessageW(render_window.load(), control_message, request.token, static_cast<LPARAM>(control::toggle_fullscreen));
		else
			tell_launcher(notice_toggle);
	}
	void windows_host::first_frame()
	{
		if (!managed())
			return;
		ULONGLONG expected = 0;
		if (first_frame_at.compare_exchange_strong(expected, GetTickCount64()))
		{
			if (mode.load() == window_mode::separate)
				log_overlay_surface(render_window.load());
			if (const auto child = render_window.load())
				PostMessageW(child, WM_NULL, 0, 0);
		}
	}
	void windows_host::shutdown()
	{
		// Separate the input queues before a healthy shutdown can block while joining emulation threads.
		if (!managed() || closing.exchange(true))
			return;
		const bool return_grant = request.hosted && has_focus.load() && game_root_foreground();
		if (return_grant)
			AllowSetForegroundWindow(request.launcher_pid);
		// A game ending itself still covers the page until the launcher has painted its return frame. Older launchers
		// do not opt in; a gone or unresponsive launcher never holds the close beyond this short paint budget.
		if (request.painted_return && request.hosted && displayed.load())
		{
			tell_launcher(game_notice(notice_closing));
			const HANDLE waits[]{page_ready.value, launcher.value};
			WaitForMultipleObjects(2, waits, FALSE, 350);
		}
		return_foreground(return_grant);
		if (const auto child = render_window.load())
			PostMessageW(child, control_message, request.token, static_cast<LPARAM>(control::launcher));
	}
	bool windows_host::event(QEvent* event)
	{
		if (!managed())
			return false;
		if (event->type() == recovery_event)
		{
			recover(qt_window);
			return true;
		}
		if (event->type() == QEvent::ScreenChangeInternal || event->type() == QEvent::Move)
			SetEvent(monitor_changed.value);
		if (request.hosted && event->type() == geometry_event)
		{
			game.resize(static_cast<geometry_change*>(event)->size);
			return true;
		}
		return false;
	}
	void windows_host::post(QEvent* event)
	{
		if (!closing.load())
			QCoreApplication::postEvent(&game, event);
		else
			delete event;
	}
	void windows_host::focus(bool value)
	{
		if (has_focus.exchange(value) == value)
			return;
		game_host_log.notice("Game keyboard focus: %s", value ? "game" : "background");
		if (!value)
			raw_keys->release();
		g_game_window_focused = value;
		post(new QFocusEvent(value ? QEvent::FocusIn : QEvent::FocusOut));
	}
	// The player is in front of the game: its own window, or the launcher it is drawn in or owned by.
	bool windows_host::game_root_foreground() const
	{
		const auto child = render_window.load();
		switch (mode.load())
		{
		case window_mode::in_launcher: break;
		case window_mode::over_launcher: return foreground_within(child) || foreground_within(request.parent);
		case window_mode::separate: return foreground_within(child);
		}
		return foreground_within(request.parent);
	}
	void CALLBACK windows_host::foreground_event(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
	{
		if (event_owner)
		{
			const auto child = event_owner->render_window.load();
			const bool front = event_owner->game_root_foreground();
			// Restore the active game's keyboard target only on foreground transitions, never by polling. A child window
			// takes the focus inside the launcher's active window; an owned window must take the activation itself, which
			// waits until it cancels nothing (try_hand_back).
			if (child && event_owner->displayed.load() && !event_owner->closing.load() && front && GetFocus() != child)
			{
				if (event_owner->mode.load() == window_mode::over_launcher)
				{
					event_owner->hand_back_pending = true;
					event_owner->try_hand_back(child);
				}
				else
					SetFocus(child);
			}
			event_owner->focus(child && front && GetFocus() == child);
		}
	}
	// An owned window follows each move and resize of the launcher as it happens, not only when the launcher asks.
	void CALLBACK windows_host::launcher_moved(HWINEVENTHOOK, DWORD, HWND moved, LONG object, LONG item, DWORD, DWORD)
	{
		if (event_owner && moved == event_owner->request.parent && object == OBJID_WINDOW && item == CHILDID_SELF &&
			event_owner->mode.load() == window_mode::over_launcher)
			if (const auto child = event_owner->render_window.load())
				event_owner->place_popup(child);
	}
	void windows_host::publish_geometry(HWND child)
	{
		RECT bounds{};
		if (!GetClientRect(child, &bounds))
			return;
		const auto dpi = std::max(GetDpiForWindow(child), 96u);
		width.store(std::max(bounds.right, 1L));
		height.store(std::max(bounds.bottom, 1L));
		post(new geometry_change(QSize(MulDiv(width.load(), 96, dpi), MulDiv(height.load(), 96, dpi))));
	}
	// An owned window covers the launcher's client area exactly, wherever the launcher is. A minimized launcher hides
	// its owned windows itself, so its parked position is never followed. The window's own rectangle is compared, not
	// the last one set: Windows moves windows itself on display and scale changes.
	void windows_host::place_popup(HWND child)
	{
		RECT client{}, actual{};
		POINT origin{};
		if (IsIconic(request.parent) || !GetClientRect(request.parent, &client) || !ClientToScreen(request.parent, &origin))
			return;
		const RECT target{origin.x, origin.y, origin.x + std::max(client.right, 1L), origin.y + std::max(client.bottom, 1L)};
		if (GetWindowRect(child, &actual) && EqualRect(&target, &actual))
			return;
		normal_bounds = place_overlay_surface(child, request.parent);
	}
	// The launcher's thread is moving or sizing its window, or shows a menu: activating another window would end that.
	bool windows_host::launcher_busy() const
	{
		GUITHREADINFO info{};
		info.cbSize = sizeof(info);
		return GetGUIThreadInfo(launcher_thread, &info) &&
		       (info.flags & (GUI_INMOVESIZE | GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
	}
	// Physical buttons, whichever is primary: a press on the launcher's frame can be the start of a drag.
	bool windows_host::mouse_button_down()
	{
		return ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) != 0;
	}
	// An owned window takes the keyboard back from its launcher once that cancels nothing; called on each pass of the
	// window thread's loop while it waits.
	void windows_host::try_hand_back(HWND child)
	{
		if (!hand_back_pending)
			return;
		if (!displayed.load() || closing.load() || mode.load() != window_mode::over_launcher)
		{
			hand_back_pending = false;
			return;
		}
		const bool game_in_front = foreground_within(child);
		if (game_in_front && GetFocus() != child)
			SetFocus(child);
		switch (plan_hand_back(game_in_front, foreground_within(request.parent), launcher_busy(), mouse_button_down()))
		{
		case hand_back::none: hand_back_pending = false; break;
		case hand_back::later: break;
		case hand_back::now:
			hand_back_pending = false;
			SetForegroundWindow(child);
			SetFocus(child);
			break;
		}
	}
	void windows_host::follow_launcher(HWND child)
	{
		place_popup(child);
		if (!follow_hook)
			follow_hook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, launcher_moved,
				request.launcher_pid, GetWindowThreadProcessId(request.parent, nullptr), WINEVENT_OUTOFCONTEXT);
	}
	void windows_host::resize(HWND child)
	{
		if (mode.load() != window_mode::in_launcher)
		{
			if (mode.load() == window_mode::over_launcher)
				place_popup(child);
			publish_geometry(child);
			return;
		}
		RECT bounds{};
		if (!GetClientRect(request.parent, &bounds))
			return;
		SetWindowPos(child, HWND_TOP, 0, 0, std::max(bounds.right, 1L), std::max(bounds.bottom, 1L), SWP_NOACTIVATE);
		publish_geometry(child);
	}
	void windows_host::raise(HWND child)
	{
		SetWindowPos(child, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	}
	// The launcher's child windows in order, top first, for the log: what could be drawn over the game.
	void windows_host::log_layers(HWND child, const char* when)
	{
		std::string layers;
		int count = 0;
		for (HWND w = GetWindow(request.parent, GW_CHILD); w && count < 12; w = GetWindow(w, GW_HWNDNEXT), ++count)
		{
			wchar_t name[64]{};
			GetClassNameW(w, name, 63);
			DWORD pid = 0;
			GetWindowThreadProcessId(w, &pid);
			RECT r{};
			GetWindowRect(w, &r);
			layers += fmt::format("%s%s[%s pid %u %s ex 0x%x %dx%d]", count ? " " : "", w == child ? "*" : "", printable_ascii(name), pid,
				IsWindowVisible(w) ? "shown" : "hidden", static_cast<u32>(GetWindowLongPtrW(w, GWL_EXSTYLE)), static_cast<int>(r.right - r.left),
				static_cast<int>(r.bottom - r.top));
		}
		game_host_log.notice("Hosted layers %s (top first, * = game): %s", when, layers);
	}
	// A surface made before the hosted window had its final size and visibility can present nowhere on some PCs: the
	// game ran and played sound while the launcher showed, until a display mode change resized the window. Shrinking the
	// window by a pixel for a moment rebuilds the surface the same way, once after the first frame and after every show.
	void windows_host::refresh_surface(HWND child, ULONGLONG now)
	{
		if (!refresh_due || now < refresh_due)
			return;
		RECT bounds{};
		if (!refresh_shrunk && GetClientRect(request.parent, &bounds) && bounds.bottom > 2)
		{
			SetWindowPos(child, HWND_TOP, 0, 0, std::max(bounds.right, 1L), bounds.bottom - 1, SWP_NOACTIVATE);
			publish_geometry(child);
			refresh_shrunk = true;
			refresh_due = now + refresh_shrunk_for;
			return;
		}
		resize(child);
		refresh_shrunk = false;
		refresh_due = 0;
		refresh_done = now;
		refreshed_once = true;
		log_layers(child, "after the surface refresh");
	}
	// Moves the render window out of the launcher's child list into a top-level window the launcher owns. Owned, it stays
	// above the launcher, follows it and has no taskbar button, so it still looks like one window; and no layer of the
	// launcher's page can cover a top-level window. The render HWND and its Vulkan surface stay the same.
	bool windows_host::make_owned_popup(HWND child, std::string_view reason)
	{
		const bool shown = displayed.load();
		const bool owned_focus = has_focus.load() && foreground_within(request.parent);
		// Hidden while it changes hands, so no window without an owner is ever shown, not even for a moment: it would
		// flash a taskbar button.
		if (shown)
			ShowWindow(child, SW_HIDE);
		SetLastError(0);
		if (!SetParent(child, nullptr) && GetLastError())
		{
			game_host_log.error("The game window could not leave the launcher window: %u", GetLastError());
			if (shown)
				ShowWindow(child, SW_SHOWNOACTIVATE);
			return false;
		}
		const auto set = [child](int field, LONG_PTR value)
		{
			SetLastError(0);
			return SetWindowLongPtrW(child, field, value) || !GetLastError();
		};
		// On a top-level window GWLP_HWNDPARENT sets the owner. Verify the hidden window before publishing the move.
		if (!set(GWL_STYLE, popup_style) || !set(GWL_EXSTYLE, surface_ex_style(window_mode::over_launcher)) ||
			!set(GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(request.parent)) ||
			!owned_popup(request.parent, GetWindow(child, GW_OWNER), static_cast<DWORD>(GetWindowLongPtrW(child, GWL_STYLE)),
				static_cast<DWORD>(GetWindowLongPtrW(child, GWL_EXSTYLE))))
		{
			game_host_log.error("The game window could not become an owned popup.");
			if (GetWindow(child, GW_OWNER))
				set(GWLP_HWNDPARENT, 0);
			set(GWL_STYLE, WS_CHILD | WS_CLIPSIBLINGS);
			set(GWL_EXSTYLE, surface_ex_style(window_mode::in_launcher));
			SetParent(child, request.parent);
			if (GetParent(child) == request.parent && (GetWindowLongPtrW(child, GWL_STYLE) & WS_CHILD))
			{
				resize(child);
				if (shown)
					ShowWindow(child, SW_SHOWNOACTIVATE);
			}
			else
				game_host_log.error("The launcher child window could not be restored.");
			return false;
		}
		mode.store(window_mode::over_launcher);
		// The surface refresh runs only in the launcher window: one under way now would hold every sample of the check
		// from here on. Following the launcher gives the window its full size back.
		refresh_due = 0;
		refresh_shrunk = false;
		pbd::presentation::journal::get().hosted(false);
		follow_launcher(child);
		SetWindowPos(child, HWND_TOP, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOACTIVATE | (shown ? SWP_SHOWWINDOW : 0));
		publish_geometry(child);
		if (owned_focus)
		{
			hand_back_pending = true;
			try_hand_back(child);
		}
		tell_launcher(game_notice(notice_own_window));
		game_host_log.warning("The game draws in its own window over the launcher from now on: %s.", reason);
		return true;
	}
	const char* windows_host::surface_name() const
	{
		switch (mode.load())
		{
		case window_mode::in_launcher: return "in the launcher window";
		case window_mode::over_launcher: return "own window";
		case window_mode::separate: return "Steam window";
		}
		return "";
	}
	// What a sample of the on-screen check waits for, or null. While the player is elsewhere other windows can cover the
	// game, and a surface refresh has to settle first.
	const char* windows_host::sample_held_by(ULONGLONG now) const
	{
		if (refresh_due || refresh_shrunk || now < refresh_done + refresh_settles_for)
			return "a surface refresh";
		if (IsIconic(request.parent))
			return "the launcher to be restored";
		return game_root_foreground() ? nullptr : "the player to be in front";
	}
	// One step of the running on-screen check, and what follows from its verdict.
	void windows_host::check_screen(HWND child, ULONGLONG now)
	{
		if (!check.due(now) || !displayed.load() || closing.load())
			return;
		const bool own_window = mode.load() != window_mode::in_launcher;
		const auto verdict = check.step({child, own_window, surface_name(), sample_held_by(now)}, now);
		if (!verdict)
			return;
		// The hidden child's last sample is what the launcher shows: the view an own window must change.
		if (screen_hidden(*verdict) && !own_window && make_owned_popup(child, screen_verdict_name(*verdict)))
		{
			check.start(check.last());
			return;
		}
		// Nothing of the launcher can cover a top-level window. A picture still missing there is beyond what moving
		// windows can mend, and a desktop read can miss a picture the display shows directly, so the game keeps its
		// window as it is and the player has Shift+F11 for the launcher's way out; the log keeps the evidence.
		if (screen_hidden(*verdict))
			game_host_log.warning("The screen still showed no game picture (%s); the game keeps its window.", surface_name());
		check.pass();
	}
	// Shift+F11 (escape_key): the player sees no picture. A game in the launcher window moves into its own window, the
	// fix the on-screen check would make; one there already asks the launcher for its way out.
	void windows_host::player_escape(HWND child)
	{
		game_host_log.warning("The player pressed Shift+F11: no game picture for them (%s).", surface_name());
		if (mode.load() == window_mode::in_launcher && make_owned_popup(child, "the player pressed Shift+F11"))
		{
			check.start({});
			return;
		}
		tell_launcher(game_notice(notice_player_escape));
	}
	void windows_host::return_foreground(bool already_granted)
	{
		// The standalone window owns focus directly; its hosted-child focus flag is never set.
		const bool grant = already_granted || (request.hosted ? has_focus.load() && game_root_foreground() : foreground_within(qt_window));
		if (grant)
			AllowSetForegroundWindow(request.launcher_pid);
		tell_launcher(game_notice(grant ? notice_returned_with_focus : notice_returned));
	}
	void windows_host::update_rate()
	{
		if (auto sample = monitor_rate(request.hosted ? render_window.load() : qt_window))
			rate.store(std::move(*sample));
	}
	// Hands a launcher command to the window thread.
	bool windows_host::post_command(control action)
	{
		const auto child = render_window.load();
		return child && PostMessageW(child, control_message, request.token, static_cast<LPARAM>(action));
	}
	std::string_view windows_host::answer(std::string_view text)
	{
		audio_control audio;
		strip_control strip;
		const auto action = parse_control(text, static_cast<std::uint32_t>(request.token), &audio, &strip);
		bool accepted = action != control::none;
		visibility_answer seen;
		switch (action)
		{
		case control::none: break;
		case control::audio: pbd::player_volume::set(audio.volume, audio.muted, audio.revision); break;
		case control::strip: pbd::settings_menu::set_launcher_strip(strip.choice, strip.revision); break;
		case control::visible: seen = observe_visibility("check"); break;
		case control::recover:
			accepted = presentation_ready();
			if (accepted && request.hosted)
				accepted = post_command(action);
			else if (accepted)
				post(new QEvent(static_cast<QEvent::Type>(recovery_event)));
			break;
		default:
			if (action == control::resize)
				update_rate();
			if (request.hosted)
				accepted = post_command(action);
			else if (action == control::close)
				accepted = PostMessageW(qt_window, WM_CLOSE, 0, 0) != FALSE;
			break;
		}
		return control_response(action, accepted, seen.verified, seen.front, seen.pending);
	}
	bool windows_host::presentation_ready() const
	{
		return !closing.load() && frame_ready();
	}
	bool windows_host::frame_ready() const
	{
		return can_show_frame(first_frame_at.load() != 0, pbd::held_presentation::output().can_show());
	}
	windows_host::visibility_answer windows_host::observe_visibility(const char* action)
	{
		const auto child = request.hosted ? render_window.load() : qt_window;
		const bool popup = request.hosted && mode.load() == window_mode::over_launcher;
		const auto root = request.hosted && mode.load() == window_mode::in_launcher ? request.parent : child;
		const auto observed = observe_window_visibility(child, root, popup ? request.parent : nullptr);
		const auto& value = observed.state;
		const bool ready = presentation_ready();
		const bool on_screen = !request.hosted || check.passed();
		game_host_log.notice("Window visibility %s: ready=%d exists=%d visible=%d minimized=%d cloakKnown=%d cloaked=%d rect=%d,%d,%d,%d "
							 "clippedRect=%d,%d,%d,%d monitor=%d foreground=%d screen=%s %s",
			action, ready, value.exists, value.visible, value.minimized, value.cloak_known, value.cloaked, observed.bounds.left, observed.bounds.top,
			observed.bounds.right, observed.bounds.bottom, observed.clipped.left, observed.clipped.top, observed.clipped.right, observed.clipped.bottom,
			value.on_screen, value.foreground, on_screen ? "passed" : "pending", observe_launcher_visibility(request.parent).describe());
		if (value.on_screen)
			game_host_log.notice("Window monitor: rect=%d,%d,%d,%d workArea=%d,%d,%d,%d dpi=%u",
				observed.screen.rcMonitor.left, observed.screen.rcMonitor.top, observed.screen.rcMonitor.right, observed.screen.rcMonitor.bottom,
				observed.screen.rcWork.left, observed.screen.rcWork.top, observed.screen.rcWork.right, observed.screen.rcWork.bottom, GetDpiForWindow(child));
		return {ready && value.verified() && on_screen, value.verified(), request.hosted ? game_root_foreground() : foreground_within(qt_window),
			screen_check_pending(request.hosted && mode.load() != window_mode::in_launcher, ready && value.verified(), on_screen)};
	}
	void windows_host::recover(HWND child)
	{
		const auto observed = observe_visibility("before recovery");
		if (!presentation_ready() || !child || !IsWindow(child))
			return;
		// The launcher asks while the visible answer is NO, which it is while the check runs.
		if (request.hosted && recovery_skipped(check.running() && !check.passed(), observed.window_verified))
		{
			game_host_log.notice("Window recovery skipped: the window is shown and in front, and the screen check is running.");
			return;
		}
		if (request.hosted)
			command(child, control::game);
		else
			game.showNormal();
		// An owned window goes where the launcher goes, so the launcher is what is put back on screen.
		const auto root = request.hosted && mode.load() != window_mode::separate ? request.parent : child;
		const auto recovery = recover_window_position(root);
		if (request.hosted)
		{
			ShowWindow(child, SW_SHOWNOACTIVATE);
			resize(child);
			if (mode.load() == window_mode::in_launcher)
			{
				raise(child);
				refresh_shrunk = false;
				refresh_due = GetTickCount64() + refresh_after_show;
			}
			if (foreground_within(root))
				SetFocus(child);
		}
		pbd::output_gain::output().visible(true);
		game_host_log.notice("Window recovery: restore=%d fit=%d foreground=%d target=%d,%d,%d,%d",
			recovery.restored, recovery.positioned, recovery.foreground, recovery.target.x, recovery.target.y, recovery.target.width, recovery.target.height);
		observe_visibility("after recovery");
	}
	// Takes the game off the screen with its sound, its keyboard and its screen check.
	void windows_host::hide(HWND child)
	{
		displayed.store(false);
		check.stop();
		pbd::output_gain::output().visible(false);
		focus(false);
		ShowWindow(child, SW_HIDE);
	}
	void windows_host::command(HWND child, control value)
	{
		switch (value)
		{
		case control::recover: recover(child); break;
		case control::escape: send_escape(); break;
		case control::resize: resize(child); break;
		case control::launcher: give_way(child); break;
		case control::game:
			if (!closing.load())
				show(child);
			break;
		case control::close: close(child); break;
		case control::toggle_fullscreen:
			if (mode.load() == window_mode::separate)
				toggle_own_fullscreen(child);
			break;
		default: break;
		}
	}
	// The player's Esc while the launcher had the keyboard (its dropdown over the game): it reaches the game as the player's
	// own Esc would, a press and a release of the key, so the game's menu opens as it always does.
	void windows_host::send_escape()
	{
		post_key(WM_KEYDOWN, VK_ESCAPE, static_cast<LPARAM>(0x00010001), Qt::NoModifier);
		post_key(WM_KEYUP, VK_ESCAPE, static_cast<LPARAM>(0xc0010001u), Qt::NoModifier);
	}
	// The launcher is to be seen.
	void windows_host::give_way(HWND child)
	{
		// A top-level game window in front hands the foreground back to the launcher before it hides.
		if (mode.load() != window_mode::in_launcher && foreground_within(child))
		{
			AllowSetForegroundWindow(request.launcher_pid);
			SetForegroundWindow(request.parent);
		}
		show_requested = false;
		hide(child);
		SetEvent(page_ready.value);
	}
	void windows_host::close(HWND child)
	{
		show_requested = false;
		return_foreground();
		hide(child);
		PostMessageW(qt_window, WM_CLOSE, 0, 0);
	}
	// The launcher repeats its command to show the game on every focus, move and resize of its window. Only a real show
	// (hidden to visible) shows the window and rebuilds the surface: a rebuild on each repeat drops frames and opens the
	// one-pixel strip where the launcher shows through, which a launcher filling the same screen does constantly.
	void windows_host::show(HWND child)
	{
		show_requested = true;
		if (!frame_ready())
			return;
		const auto where = mode.load();
		const bool shown = !displayed.load();
		if (shown && where == window_mode::separate)
			normal_bounds = place_overlay_surface(child, request.parent);
		else if (shown && where == window_mode::over_launcher)
			follow_launcher(child);
		displayed.store(true);
		if (shown)
		{
			// What the screen shows before the game: the view the game must replace for the check to pass.
			auto launcher_view = check.look_before_show(child);
			ResetEvent(page_ready.value);
			ShowWindow(child, SW_SHOWNOACTIVATE);
			pbd::output_gain::output().visible(true);
			check.start(std::move(launcher_view));
		}
		if (where == window_mode::in_launcher)
		{
			raise(child);
			if (shown && first_frame_at.load())
				refresh_due = GetTickCount64() + refresh_after_show;
			if (shown)
				log_layers(child, "when shown");
		}
		take_keyboard(child, shown);
		if (shown)
			game_host_log.notice("Hosted first frame shown; keyboard focus %s", has_focus.load() ? "game" : "background");
		tell_launcher(game_notice(notice_frame_shown));
	}
	void windows_host::take_keyboard(HWND child, bool shown)
	{
		const auto where = mode.load();
		// An owned window takes the keyboard on a real show, once that cancels nothing. The repeats come with every focus,
		// move and resize of the launcher; one handed back on each would take the activation in the middle of a drag by the
		// launcher's frame. The launcher's activation is followed by foreground_event instead.
		const bool popup = where == window_mode::over_launcher;
		if (popup && !shown)
			return;
		if (raise_on_show(shown, foreground_within(request.parent), foreground_within(child),
				popup && launcher_busy(), popup && mouse_button_down()))
		{
			come_to_front(child);
			if (!popup)
				return;
		}
		if (popup)
		{
			hand_back_pending = true;
			try_hand_back(child);
		}
		else if (foreground_within(request.parent))
		{
			if (where == window_mode::separate)
				SetForegroundWindow(child);
			SetFocus(child);
		}
	}
	// A game the player started shows while they are in another app (a match found, a lobby turn): it comes to the front, so
	// its first input reaches it and Windows runs it as the foreground program.
	void windows_host::come_to_front(HWND child)
	{
		LASTINPUTINFO input{sizeof(input)};
		DWORD lock_ms = 0;
		const bool timed = GetLastInputInfo(&input) && SystemParametersInfoW(SPI_GETFOREGROUNDLOCKTIMEOUT, 0, &lock_ms, 0);
		const DWORD idle_ms = GetTickCount() - input.dwTime;
		const bool front = bring_to_front(mode.load() == window_mode::separate ? child : request.parent);
		game_host_log.notice("Hosted game shown behind another window; brought to the front: %s", front ? "yes" : "no");
		if (timed)
			game_host_log.notice("Foreground lock: last input %u ms before the raise, lock time %u ms", idle_ms, lock_ms);
		if (front)
			SetFocus(child);
	}
	// F11 in a Steam launch's window: the whole monitor, or the place it had before.
	void windows_host::toggle_own_fullscreen(HWND child)
	{
		RECT bounds{};
		MONITORINFO monitor{sizeof(monitor)};
		if (!GetWindowRect(child, &bounds) || !GetMonitorInfoW(MonitorFromWindow(child, MONITOR_DEFAULTTONEAREST), &monitor))
			return;
		if (EqualRect(&bounds, &monitor.rcMonitor))
			bounds = normal_bounds;
		else
		{
			normal_bounds = bounds;
			bounds = monitor.rcMonitor;
		}
		SetWindowPos(child, HWND_TOP, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE);
	}
	LRESULT CALLBACK windows_host::dispatch(HWND child, UINT message, WPARAM key, LPARAM value)
	{
		auto* self = reinterpret_cast<windows_host*>(GetWindowLongPtrW(child, GWLP_USERDATA));
		if (message == WM_NCCREATE)
		{
			self = static_cast<windows_host*>(reinterpret_cast<CREATESTRUCTW*>(value)->lpCreateParams);
			SetWindowLongPtrW(child, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
		}
		if (!self)
			return DefWindowProcW(child, message, key, value);
		switch (message)
		{
		case WM_SETFOCUS: self->focus(true); return 0;
		case WM_KILLFOCUS: self->focus(false); return 0;
		case WM_SIZE: self->publish_geometry(child); return 0;
		case WM_KEYDOWN:
		case WM_KEYUP:
		case WM_SYSKEYDOWN:
		case WM_SYSKEYUP:
		{
			self->raw_keys->window_key({message, static_cast<std::uint16_t>(key), static_cast<std::uint32_t>(value)});
			// With the raw keyboard the window keeps only F11 and Alt+F4; every key message still stops here.
			if (!self->raw_keys_active() || key == VK_F11 || (key == VK_F4 && (value & (1 << 29))))
				self->keyboard(child, message, key, value);
			return 0;
		}
		case control_message:
			if (key != self->request.token)
				return 0;
			self->command(child, static_cast<control>(value));
			return 0;
		case WM_DPICHANGED:
		case WM_DPICHANGED_AFTERPARENT:
		case WM_DISPLAYCHANGE: self->resize(child); return 0;
		case WM_CLOSE: self->command(child, control::close); return 0;
		case WM_DESTROY:
			self->render_window.store(nullptr);
			PostQuitMessage(0);
			return 0;
		case WM_LBUTTONDOWN:
		case WM_RBUTTONDOWN:
		case WM_MBUTTONDOWN:
		case WM_LBUTTONDBLCLK:
		case WM_RBUTTONDBLCLK:
		case WM_MBUTTONDBLCLK:
			// The game keeps the mouse until the last button is up, also outside its window.
			SetFocus(child);
			SetCapture(child);
			if (const auto down = pointer_down(message, pbd::settings_menu::showing().load()); down != message)
				self->pointer(child, down, key, value);
			self->pointer(child, message, key, value);
			return 0;
		case WM_LBUTTONUP:
		case WM_RBUTTONUP:
		case WM_MBUTTONUP:
			if (!(key & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)) && GetCapture() == child)
				ReleaseCapture();
			self->pointer(child, message, key, value);
			return 0;
		case WM_MOUSEMOVE:
		case WM_MOUSEWHEEL: self->pointer(child, message, key, value); return 0;
		default: break;
		}
		return DefWindowProcW(child, message, key, value);
	}
	HWND windows_host::create_window()
	{
		WNDCLASSW type{};
		type.lpfnWndProc = dispatch;
		type.hInstance = GetModuleHandleW(nullptr);
		type.lpszClassName = L"PbdHostedGame";
		type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		type.style = CS_DBLCLKS;
		RegisterClassW(&type);
		// Steam needs the render surface and foreground root to belong to this process, so its window has no owner and
		// its own taskbar button. Any other top-level game window is owned by the launcher: no taskbar button, always
		// above it. The same first-frame, paint-before-return and private control protocol govern when either appears.
		const auto where = mode.load();
		return CreateWindowExW(surface_ex_style(where), type.lpszClassName, L"PROJECT BACKDASH",
			(where == window_mode::in_launcher ? WS_CHILD : WS_POPUP) | WS_CLIPSIBLINGS,
			0, 0, 160, 90, where == window_mode::separate ? nullptr : request.parent, nullptr, type.hInstance, this);
	}
	void windows_host::place_window(HWND child)
	{
		switch (mode.load())
		{
		case window_mode::in_launcher: break;
		case window_mode::over_launcher:
			follow_launcher(child);
			game_host_log.notice("Windowed: the game draws in its own window over the launcher, owned by it.");
			break;
		case window_mode::separate:
			normal_bounds = place_overlay_surface(child, request.parent);
			game_host_log.notice("Steam launch: game-owned top-level render window; keyboard uses window messages.");
			break;
		}
		game_host_log.notice("Displays (adapter driving each): %s", display_adapters());
		resize(child);
	}
	// Handles the messages waiting now. False once the window was told to quit.
	bool windows_host::pump_messages(const std::stop_token& stop)
	{
		MSG message{};
		while (!stop.stop_requested() && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			if (message.message == WM_QUIT)
				return false;
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		return true;
	}
	// What the window thread looks after between messages, at least every 50 ms.
	void windows_host::update_window(HWND child)
	{
		if (show_requested && !displayed.load() && frame_ready())
			command(child, control::game);
		if (displayed.load() && !pbd::held_presentation::output().can_show())
			hide(child);
		const auto now = GetTickCount64();
		if (mode.load() == window_mode::in_launcher && displayed.load() && !IsIconic(request.parent))
		{
			if (GetWindow(request.parent, GW_CHILD) != child)
				raise(child);
			const auto first = first_frame_at.load();
			if (first && !refreshed_once && !refresh_due)
				refresh_due = first + refresh_after_first_frame;
			refresh_surface(child, now);
		}
		// The screen, not the window order, decides whether the game is seen (on_screen_check).
		check_screen(child, now);
		try_hand_back(child);
	}
	void windows_host::run_window(std::promise<HWND>& ready, std::stop_token stop)
	{
		SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(request.parent));
		const auto child = create_window();
		render_window.store(child);
		if (!child)
		{
			ready.set_value(nullptr);
			return;
		}
		event_owner = this;
		const auto foreground = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
			foreground_event, 0, 0, WINEVENT_OUTOFCONTEXT);
		if (!foreground)
		{
			DestroyWindow(child);
			event_owner = nullptr;
			ready.set_value(nullptr);
			return;
		}
		place_window(child);
		ready.set_value(child);
		bool announced = false;
		while (!stop.stop_requested())
		{
			// The window can close while its process is still shutting down. Do not keep a surface or accept another
			// show against that dead owner, even if its numeric handle is reused by a different process.
			if (!launcher_window_exists(request.parent, request.launcher_pid))
				break;
			// A parked game must not claim the launcher's input or replace a visible Practice window.
			if (!announced && pbd::held_presentation::output().can_show())
			{
				tell_launcher(game_notice(notice_frame_notices));
				tell_launcher(game_notice(notice_hosted));
				announced = true;
			}
			if (MsgWaitForMultipleObjects(1, &stop_event.value, FALSE, 50, QS_ALLINPUT) == WAIT_OBJECT_0)
				break;
			if (!pump_messages(stop))
				break;
			update_window(child);
		}
		// Owner destruction can destroy the surface while dispatching a message, which exits through WM_QUIT rather
		// than the next loop check. Both routes must also close the hidden Qt window.
		if (!launcher_window_exists(request.parent, request.launcher_pid))
			PostMessageW(qt_window, WM_CLOSE, 0, 0);
		if (follow_hook)
			UnhookWinEvent(follow_hook);
		follow_hook = nullptr;
		UnhookWinEvent(foreground);
		event_owner = nullptr;
		if (IsWindow(child))
			DestroyWindow(child);
	}
} // namespace pbd::game_host
