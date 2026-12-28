#include "Emu/PBD/platform/windows/pbd_game_host_screen_check.h"
#include "Emu/PBD/platform/windows/pbd_game_host_platform.h"
#include "Utilities/StrFmt.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace pbd::game_host
{
	namespace
	{
		std::string describe_points(const std::array<std::uint32_t, screen_points>& colours)
		{
			std::string text;
			for (const auto colour : colours)
				text += fmt::format("%s%06x", text.empty() ? "" : ",", colour);
			return text;
		}

		// Where the window shows the check's points. A frame that does not fit the window has two readings of each point
		// (screen_sample::scaled).
		struct points_on_screen
		{
			POINT origin{}; // the client area's top left
			std::uint32_t width = 0, height = 0;
			std::uint32_t drawn_width = 0, drawn_height = 0, image_width = 0, image_height = 0; // the frame's; 0 without one
			std::uint32_t readings = 1;

			std::uint32_t x(std::uint32_t point, std::uint32_t reading) const
			{
				return pbd::screen_check::client_x(point, drawn_width, image_width, width, reading != 0);
			}
			std::uint32_t y(std::uint32_t point, std::uint32_t reading) const
			{
				return pbd::screen_check::client_y(point, drawn_height, image_height, height, reading != 0);
			}
		};

		// A bit for each point whose spots show the game's window or the launcher's: another program's window there proves
		// nothing.
		std::uint32_t usable_points(const points_on_screen& at, HWND launcher, HWND game_root)
		{
			std::uint32_t usable = (1u << screen_points) - 1;
			for (std::uint32_t reading = 0; reading < at.readings; ++reading)
				for (std::uint32_t i = 0; i < screen_points; ++i)
				{
					const auto over = WindowFromPoint({at.origin.x + static_cast<LONG>(at.x(i, reading)), at.origin.y + static_cast<LONG>(at.y(i, reading))});
					const auto root = over ? GetAncestor(over, GA_ROOT) : nullptr;
					if (!root || (root != launcher && root != game_root))
						usable &= ~(1u << i);
				}
			return usable;
		}

		// Reads the desktop's colours at the points. Each read waits on the compositor, and this thread shares the launcher's
		// input, so each row of points is read as a strip one pixel high at its exact position. CAPTUREBLT is left out: the
		// compositor's desktop has every window in it already, and that flag hides software cursors while it reads (remote
		// and virtual displays).
		bool read_colours(const points_on_screen& at, screen_sample& sample)
		{
			constexpr auto grid = pbd::screen_check::grid;
			const auto screen_dc = GetDC(nullptr);
			if (!screen_dc)
				return false;
			const auto memory = CreateCompatibleDC(screen_dc);
			BITMAPINFO info{};
			info.bmiHeader.biSize = sizeof(info.bmiHeader);
			info.bmiHeader.biWidth = static_cast<LONG>(at.width);
			info.bmiHeader.biHeight = -static_cast<LONG>(at.readings * grid);
			info.bmiHeader.biPlanes = 1;
			info.bmiHeader.biBitCount = 32;
			info.bmiHeader.biCompression = BI_RGB;
			void* bits = nullptr;
			const auto bitmap = memory ? CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
			bool read = bitmap && bits;
			if (read)
			{
				const auto previous = SelectObject(memory, bitmap);
				for (std::uint32_t row = 0; row < at.readings * grid; ++row)
				{
					const int y = at.origin.y + static_cast<int>(at.y(row % grid * grid, row / grid));
					read = BitBlt(memory, 0, static_cast<int>(row), static_cast<int>(at.width), 1, screen_dc, at.origin.x, y, SRCCOPY) && read;
				}
				GdiFlush();
				const auto* pixels = static_cast<const std::uint32_t*>(bits);
				for (std::uint32_t reading = 0; reading < at.readings; ++reading)
				{
					auto& target = reading ? sample.stretched : sample.screen;
					for (std::uint32_t i = 0; i < screen_points; ++i)
						target[i] = pixels[(reading * grid + i / grid) * at.width + at.x(i, reading)] & 0xffffff;
				}
				SelectObject(memory, previous);
			}
			if (bitmap)
				DeleteObject(bitmap);
			if (memory)
				DeleteDC(memory);
			ReleaseDC(nullptr, screen_dc);
			return read;
		}
	} // namespace

	// The composed desktop at the check's points of the game's client area, as the player sees it. `colours`: the presented
	// frame the screen is compared with, or none. A point of a scaled frame is usable only where both of its spots are.
	bool on_screen_check::read_screen(HWND child, screen_sample& sample, const pbd::screen_check::frame_colours* colours)
	{
		RECT client{};
		points_on_screen at;
		if (!GetClientRect(child, &client) || !ClientToScreen(child, &at.origin) || client.right < 8 || client.bottom < 8)
			return false;
		at.width = static_cast<std::uint32_t>(client.right);
		at.height = static_cast<std::uint32_t>(client.bottom);
		if (colours && colours->width && colours->height)
		{
			sample.frame = colours->rgb;
			sample.framed = true;
			sample.scaled = !frame_fits_window(colours->image_width, colours->image_height, client.right, client.bottom);
			at.drawn_width = colours->width;
			at.drawn_height = colours->height;
			at.image_width = colours->image_width;
			at.image_height = colours->image_height;
		}
		at.readings = sample.scaled ? 2 : 1;
		const auto started = std::chrono::steady_clock::now();
		sample.usable = usable_points(at, m_launcher, GetAncestor(child, GA_ROOT));
		const bool read = read_colours(at, sample);
		m_slowest_read_us = std::max<long long>(m_slowest_read_us,
			std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count());
		return read;
	}

	std::optional<screen_sample> on_screen_check::look_before_show(HWND child)
	{
		m_slowest_read_us = 0;
		screen_sample sample{};
		if (!read_screen(child, sample, nullptr))
			return {};
		return sample;
	}

	void on_screen_check::start(std::optional<screen_sample> launcher_view)
	{
		m_passed.store(false);
		m_started = GetTickCount64();
		m_due = m_started + screen_first_sample_ms;
		m_requested_at = m_first_at = 0;
		m_request = 0;
		m_taken = 0;
		m_first = m_last = {};
		m_launcher_view = std::move(launcher_view);
		m_held = nullptr;
	}

	void on_screen_check::log(const char* surface, std::string_view outcome, ULONGLONG now) const
	{
		game_host_log.notice("Screen check (%s): %s after %d sample(s) in %llu ms; slowest screen read %lld us; usable=0x%04x screen=%s frame=%s%s",
			surface, outcome, m_taken, m_first_at ? now - m_first_at : 0ull, m_slowest_read_us, m_last.usable,
			describe_points(m_last.screen), m_last.framed ? describe_points(m_last.frame) : std::string("none"),
			m_last.scaled ? " stretched=" + describe_points(m_last.stretched) : std::string());
	}

	// The waits of step() last as long as their causes; a check still undecided at its bound passes as one whose samples ran
	// out does, and the slow re-check goes on from when the first sample was due.
	void on_screen_check::pass_at_time_bound(const char* surface, ULONGLONG now)
	{
		if (!m_first_at)
			m_first_at = m_started + screen_first_sample_ms;
		const auto outcome = fmt::format("inconclusive at the time bound, passed; re-checking (samples last waited for %s)",
			m_held ? m_held : "nothing");
		log(surface, outcome, now);
		pass();
	}

	// Pairs the screen with the colours of an image presented after it was asked for, or with none when the renderer does not
	// answer in time. Empty while the answer is awaited.
	std::optional<screen_sample> on_screen_check::take_sample(HWND child, ULONGLONG now)
	{
		auto& frames = pbd::screen_check::frames();
		if (!m_request)
		{
			m_request = frames.request();
			m_requested_at = now;
			return {};
		}
		const auto colours = frames.answered(m_request);
		if (!colours && now - m_requested_at < screen_answer_ms)
			return {};
		m_request = 0;
		screen_sample sample{};
		if (!read_screen(child, sample, colours ? &*colours : nullptr))
			sample.usable = 0;
		return sample;
	}

	screen_verdict on_screen_check::judge(const screen_sample& sample, bool own_window) const
	{
		if (m_force_hidden)
			return screen_verdict::forced_hidden;
		const auto* launcher_view = m_launcher_view ? &*m_launcher_view : nullptr;
		if (m_taken == 1)
			return screen_confirmed(sample, launcher_view) ? screen_verdict::confirmed : screen_verdict::undecided;
		return judge_screen(launcher_view, m_first, m_last, sample, own_window);
	}

	void on_screen_check::plan_next(const char* surface, ULONGLONG now)
	{
		const auto next = schedule_after_undecided(now - m_first_at, m_taken, passed());
		if (next.pass)
		{
			// Screen reads can miss a picture the display shows directly, and windows of other programs can cover points,
			// so no evidence either way passes; the slow re-check goes on.
			log(surface, "inconclusive, passed; re-checking", now);
			pass();
		}
		if (!next.next_ms)
		{
			log(surface, "re-check over, inconclusive", now);
			stop();
			return;
		}
		m_due = now + next.next_ms;
	}

	std::optional<screen_verdict> on_screen_check::step(const window_state& window, ULONGLONG now)
	{
		if (screen_check_overdue(window.own_window, now - m_started, passed()))
			pass_at_time_bound(window.surface, now);
		if (window.held)
		{
			// An answer asked before this wait would be paired with a screen read long after it: asked again after.
			m_held = window.held;
			m_request = 0;
			return {};
		}
		const auto sample = take_sample(window.child, now);
		if (!sample)
			return {};
		if (++m_taken == 1)
		{
			m_first = *sample;
			m_first_at = now;
		}
		const auto verdict = judge(*sample, window.own_window);
		m_last = *sample;
		if (verdict == screen_verdict::undecided)
		{
			plan_next(window.surface, now);
			return {};
		}
		stop();
		log(window.surface, screen_verdict_name(verdict), now);
		return verdict;
	}
} // namespace pbd::game_host
