#pragma once

// The game's window on Windows: a child of the launcher's window, a window the launcher owns, or a Steam launch's own.

#include "Emu/PBD/core/display/pbd_game_host_policy.h"
#include "Emu/PBD/platform/windows/pbd_raw_keyboard.h"
#include "Emu/PBD/platform/qt/pbd_window_host.h"
#include "Emu/PBD/platform/windows/pbd_game_host_pipe.h"
#include "Emu/PBD/platform/windows/pbd_game_host_platform.h"
#include "Emu/PBD/platform/windows/pbd_game_host_request.h"
#include "Emu/PBD/platform/windows/pbd_game_host_screen_check.h"

#ifdef _WIN32
#include <QEvent>
#include <QWindow>

#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

#include <windows.h>

namespace pbd::game_host
{
	// Both window messages carry the contract's token. A control_message brings a launcher command to the window's thread.
	inline constexpr UINT control_message = WM_APP + 0x43;
	inline constexpr UINT host_message = WM_APP + 0x42;
	// What a host_message tells the launcher, in its low byte; a notice about this game carries its process id above it.
	enum host_notice : LPARAM
	{
		notice_hosted = 1,              // the game draws in the launcher's window
		notice_toggle = 2,              // the player pressed the menu key
		notice_returned_with_focus = 3, // the game gave the window up and handed back the foreground
		notice_frame_shown = 4,         // the game's first frame is on screen
		notice_standalone = 5,          // the game runs in its own window
		notice_returned = 6,            // the game gave the window up without the foreground
		notice_frame_notices = 7,       // this game announces its first frame
		notice_closing = 8,             // the game is ending itself
		notice_own_window = 9,          // the game moved to its own window over the launcher
		notice_player_escape = 10,      // Shift+F11 in a game already in its own window
	};

	class windows_host final : public window_host
	{
	public:
		explicit windows_host(QWindow& target);
		~windows_host() override;
		bool managed() const override
		{
			return request.parent != nullptr;
		}
		bool configured() const override
		{
			return request.parent && request.hosted;
		}
		bool focused() const override;
		bool fullscreen() const override;
		bool visible() const override;
		std::uintptr_t native_handle() const override
		{
			return configured() ? reinterpret_cast<std::uintptr_t>(render_window.load()) : 0;
		}
		int width_px() const override
		{
			return configured() ? width.load() : 0;
		}
		int height_px() const override
		{
			return configured() ? height.load() : 0;
		}
		display_rate::sample refresh_rate() const override;
		void show_loading() override;
		void toggle_fullscreen() override;
		void first_frame() override;
		void shutdown() override;
		bool event(QEvent* event) override;

	private:
		struct visibility_answer
		{
			bool verified = false;        // the visible answer: shown, in front, and confirmed on screen
			bool window_verified = false; // the window state alone
			bool front = false;           // the player is in front of the game or the launcher it belongs to
			bool pending = false;         // the game window is shown and in front while its screen check runs
		};

		QWindow& game;
		const launcher_request request; // without a launcher its window (`parent`) is null
		HWND qt_window = nullptr;
		DWORD launcher_thread = 0;
		os_handle launcher, stop_event, monitor_changed, page_ready;
		control_pipe pipe;
		display_rate::latest rate{"Windows monitor query has no successful result (default 60 Hz)"};
		// The keyboard, read on a thread of its own (pbd_raw_keyboard.h). It outlives the window's thread.
		std::shared_ptr<raw_keyboard::sink> raw_keys;

		// Written by the window's thread and read by the others.
		std::atomic<HWND> render_window{nullptr};
		// Only a hosted game's; a standalone game keeps the first value and reads `request.hosted` before it.
		std::atomic<window_mode> mode{request.mode};
		std::atomic<bool> has_focus{false}, displayed{false};
		std::atomic<int> width{160}, height{90};
		on_screen_check check{request.parent, request.force_hidden};
		// Written by the game.
		std::atomic<ULONGLONG> first_frame_at{0};
		std::atomic<bool> closing{false};

		// The window's thread alone.
		inline static thread_local windows_host* event_owner = nullptr;
		bool show_requested = false;
		// The surface refresh (see refresh_surface): when it is due, when it last finished, and whether the window is shrunk
		// by a pixel now.
		ULONGLONG refresh_due = 0, refresh_done = 0;
		bool refresh_shrunk = false, refreshed_once = false;
		RECT normal_bounds{};
		HWINEVENTHOOK follow_hook = nullptr;
		// An owned window waits to take the keyboard back from the launcher until doing so cancels nothing (try_hand_back).
		bool hand_back_pending = false;

		// Last, so that both threads end before anything they use does.
		std::jthread window_thread, control_thread;

		void tell_launcher(LPARAM notice) const;

		// The window's thread.
		void start_window();
		void run_window(std::promise<HWND>& ready, std::stop_token stop);
		HWND create_window();
		void place_window(HWND child);
		bool pump_messages(const std::stop_token& stop);
		void update_window(HWND child);
		static LRESULT CALLBACK dispatch(HWND child, UINT message, WPARAM key, LPARAM value);

		// The game's window: its focus, its place over or in the launcher, and its surface.
		void post(QEvent* event);
		void focus(bool value);
		bool game_root_foreground() const;
		static void CALLBACK foreground_event(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
		static void CALLBACK launcher_moved(HWINEVENTHOOK, DWORD, HWND moved, LONG object, LONG item, DWORD, DWORD);
		void publish_geometry(HWND child);
		void place_popup(HWND child);
		bool launcher_busy() const;
		static bool mouse_button_down();
		void try_hand_back(HWND child);
		void follow_launcher(HWND child);
		void resize(HWND child);
		void raise(HWND child);
		void log_layers(HWND child, const char* when);
		void refresh_surface(HWND child, ULONGLONG now);
		bool make_owned_popup(HWND child, std::string_view reason);

		// Whether the player sees the picture (pbd_game_host_screen_check.h).
		const char* surface_name() const;
		const char* sample_held_by(ULONGLONG now) const;
		void check_screen(HWND child, ULONGLONG now);
		visibility_answer observe_visibility(const char* action);

		// The launcher's requests (docs/design/game-hosting.md), on the pipe's thread.
		void update_rate();
		bool post_command(control action);
		std::string_view answer(std::string_view text);

		// The commands that reach the window's thread, and the steps of showing the game.
		void command(HWND child, control value);
		void send_escape();
		void give_way(HWND child);
		void close(HWND child);
		void show(HWND child);
		void take_keyboard(HWND child, bool shown);
		void come_to_front(HWND child);
		void toggle_own_fullscreen(HWND child);
		void recover(HWND child);
		void hide(HWND child);
		void player_escape(HWND child);
		void return_foreground(bool already_granted = false);
		// A frame was presented and nothing keeps it back; and, for the other, the game is not closing.
		bool frame_ready() const;
		bool presentation_ready() const;

		// The player's input for the game (pbd_game_host_input.cpp).
		void pointer(HWND child, UINT message, WPARAM key, LPARAM value);
		void keyboard(HWND child, UINT message, WPARAM key, LPARAM value);
		void post_key(UINT message, WPARAM key, LPARAM value, Qt::KeyboardModifiers mods);
		void start_raw_keys();
		// Whether the game takes its keys from the raw keyboard and not from the window's messages.
		bool raw_keys_active() const
		{
			return raw_keys && mode.load() != window_mode::separate && raw_keys->active();
		}
	};
} // namespace pbd::game_host
#endif
