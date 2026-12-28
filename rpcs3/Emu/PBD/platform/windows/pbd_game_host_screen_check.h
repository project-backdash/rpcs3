#pragma once

// Whether the player sees the game: the composed desktop is read after each show and compared with what was presented.

#include "Emu/PBD/core/display/pbd_game_host_screen_policy.h"
#include "Emu/PBD/core/display/pbd_screen_check.h"

#ifdef _WIN32
#include <atomic>
#include <cstdint>
#include <optional>
#include <string_view>

#include <windows.h>

namespace pbd::game_host
{
	// The check of the latest show. It belongs to the window thread; passed() may be asked from any.
	class on_screen_check
	{
		const HWND m_launcher;
		const bool m_force_hidden;
		std::atomic<bool> m_passed{false};
		ULONGLONG m_due = 0;     // when the next sample is due; 0: no check is running
		ULONGLONG m_started = 0; // the show this check is for
		ULONGLONG m_requested_at = 0, m_first_at = 0;
		std::uint64_t m_request = 0; // the frame colours asked for the next sample
		int m_taken = 0;
		screen_sample m_first{}, m_last{};
		std::optional<screen_sample> m_launcher_view;
		long long m_slowest_read_us = 0;
		const char* m_held = nullptr; // what a sample last waited for, for the log

		bool read_screen(HWND child, screen_sample& sample, const pbd::screen_check::frame_colours* colours);
		void log(const char* surface, std::string_view outcome, ULONGLONG now) const;
		void pass_at_time_bound(const char* surface, ULONGLONG now);
		std::optional<screen_sample> take_sample(HWND child, ULONGLONG now);
		screen_verdict judge(const screen_sample& sample, bool own_window) const;
		void plan_next(const char* surface, ULONGLONG now);

	public:
		// Where the game draws, and what a sample has to wait for now (null: nothing).
		struct window_state
		{
			HWND child = nullptr;
			bool own_window = false;
			const char* surface = "";
			const char* held = nullptr;
		};

		// `force_hidden`: a diagnostic launcher asked every check to find the picture missing.
		on_screen_check(HWND launcher, bool force_hidden) : m_launcher(launcher), m_force_hidden(force_hidden) {}

		// The visible answer says OK only once this is true.
		bool passed() const
		{
			return m_passed.load();
		}
		void pass()
		{
			m_passed.store(true);
		}
		bool running() const
		{
			return m_due != 0;
		}
		void stop()
		{
			m_due = 0;
		}
		bool due(ULONGLONG now) const
		{
			return m_due && now >= m_due;
		}
		const screen_sample& last() const
		{
			return m_last;
		}

		// What the screen shows where the game is about to appear.
		std::optional<screen_sample> look_before_show(HWND child);
		// Starts the check of a show. `launcher_view`: the screen just before it, while the launcher was what it showed.
		void start(std::optional<screen_sample> launcher_view);
		// One step of a check that is due, from the window thread's loop. The verdict ends the check; what follows from it is
		// the caller's to do, and to pass().
		std::optional<screen_verdict> step(const window_state& window, ULONGLONG now);
	};
} // namespace pbd::game_host
#endif
