#include "Emu/PBD/core/display/pbd_game_host_screen_policy.h"

#include <algorithm>
#include <bit>

namespace pbd::game_host
{
	namespace
	{
		// Two reads of the same colour from the desktop: dithering and colour management move a channel by a few steps.
		constexpr int screen_same = 6;

		// A presented pixel against the desktop read of it: colour conversions on the way, and a frame a little older or newer
		// than the one on screen at a point with a soft edge.
		constexpr int screen_match = 20;

		// Two colours count as different beyond what the same picture read twice could explain.
		constexpr int clearly_different = 2 * screen_same;

		// How many points must say so before the game counts as hidden; and how many before the screen counts as showing the
		// game, or the game as having changed.
		constexpr std::uint32_t enough_to_hide = 10, enough_to_show = 4;

		// A presented image this many pixels off the window's client size is still the same surface: a one-pixel surface
		// refresh, or a resize the renderer has not caught up with yet. The points are fractions of each size.
		constexpr long frame_size_slack = 2;

		bool colour_near(std::uint32_t a, std::uint32_t b, int tolerance)
		{
			return colour_distance(a, b) <= tolerance;
		}

		// A desktop read of content that bypasses composition (a directly flipped surface) can come back black.
		bool colour_black(std::uint32_t colour)
		{
			return colour_near(colour, 0, 8);
		}

		bool screen_usable(const screen_sample& sample, std::uint32_t point)
		{
			return (sample.usable >> point) & 1;
		}

		// The launcher's background where the game draws something else. A black frame counts as something else: the presented
		// image is what the screen would show, and black is not the background.
		bool screen_shows_background(const screen_sample& sample)
		{
			std::uint32_t points = 0;
			for (std::uint32_t i = 0; i < screen_points; ++i)
			{
				const bool game_draws_it = sample.framed && colour_near(sample.frame[i], launcher_background, screen_same);
				points += screen_usable(sample, i) && colour_near(sample.screen[i], launcher_background, screen_same) && !game_draws_it;
			}
			return points >= enough_to_hide;
		}

		// The screen still shows the launcher's view where the game's frame differs from it. What tells is the screen unchanged
		// since before the show, wherever the window shows the frame's points, so a scaled sample counts in the launcher window,
		// where this verdict moves the game into a window of its own; in the game window only the log would follow.
		bool screen_shows_launcher(const screen_sample& launcher, const screen_sample& sample, bool own_window)
		{
			if (!sample.framed || (sample.scaled && own_window))
				return false;
			std::uint32_t still = 0, differs = 0;
			for (std::uint32_t i = 0; i < screen_points; ++i)
			{
				if (!screen_usable(launcher, i) || !screen_usable(sample, i) || colour_black(sample.screen[i]) ||
					!colour_near(sample.screen[i], launcher.screen[i], screen_same))
					continue;
				++still;
				differs += !colour_near(sample.frame[i], launcher.screen[i], clearly_different);
			}
			return still >= enough_to_hide && differs >= enough_to_show;
		}

		// The screen did not change between two samples where the game's frame did.
		bool screen_frozen(const screen_sample& first, const screen_sample& latest)
		{
			if (!first.framed || !latest.framed || first.scaled || latest.scaled)
				return false;
			std::uint32_t still = 0, moved = 0;
			for (std::uint32_t i = 0; i < screen_points; ++i)
			{
				if (!screen_usable(first, i) || !screen_usable(latest, i) || colour_black(latest.screen[i]) ||
					!colour_near(first.screen[i], latest.screen[i], screen_same))
					continue;
				++still;
				moved += !colour_near(first.frame[i], latest.frame[i], clearly_different);
			}
			return still >= enough_to_hide && moved >= enough_to_show;
		}
	} // namespace

	bool screen_check_overdue(bool own_window, std::uint64_t since_show, bool passed)
	{
		return own_window && !passed && since_show >= screen_decision_ms;
	}

	bool screen_check_pending(bool own_window, bool window_verified, bool screen_passed)
	{
		return own_window && window_verified && !screen_passed;
	}

	bool screen_hidden(screen_verdict verdict)
	{
		return verdict == screen_verdict::launcher_background || verdict == screen_verdict::launcher_unchanged ||
		       verdict == screen_verdict::frozen || verdict == screen_verdict::forced_hidden;
	}

	std::string_view screen_verdict_name(screen_verdict verdict)
	{
		switch (verdict)
		{
		case screen_verdict::confirmed: return "confirmed";
		case screen_verdict::launcher_background: return "hidden (launcher background)";
		case screen_verdict::launcher_unchanged: return "hidden (launcher still shown)";
		case screen_verdict::frozen: return "hidden (screen frozen while the game moves)";
		case screen_verdict::forced_hidden: return "hidden (forced for a test)";
		default: return "inconclusive";
		}
	}

	int colour_distance(std::uint32_t a, std::uint32_t b)
	{
		int largest = 0;
		for (int shift = 0; shift <= 16; shift += 8)
		{
			const int difference = static_cast<int>((a >> shift) & 0xff) - static_cast<int>((b >> shift) & 0xff);
			largest = std::max(largest, difference < 0 ? -difference : difference);
		}
		return largest;
	}

	bool colour_distinct(std::uint32_t colour)
	{
		return std::max({(colour >> 16) & 0xff, (colour >> 8) & 0xff, colour & 0xff}) >= 48;
	}

	// The points that show the game, in the reading that has more of them.
	static std::uint32_t matching_points(const screen_sample& sample, const screen_sample* launcher)
	{
		if (!sample.framed)
			return 0;
		std::uint32_t unscaled = 0, stretched = 0;
		for (std::uint32_t i = 0; i < screen_points; ++i)
		{
			const auto colour = sample.frame[i];
			const bool launcher_had_it = launcher && screen_usable(*launcher, i) && colour_near(launcher->screen[i], colour, screen_match);
			const bool counts = screen_usable(sample, i) && colour_distinct(colour) && !launcher_had_it;
			unscaled += counts && colour_near(sample.screen[i], colour, screen_match);
			stretched += counts && sample.scaled && colour_near(sample.stretched[i], colour, screen_match);
		}
		return std::max(unscaled, stretched);
	}

	std::string describe_sample(const screen_sample& sample, const screen_sample* launcher)
	{
		const auto usable = std::to_string(std::popcount(sample.usable)) + " of " + std::to_string(screen_points) + " points usable, ";
		if (!sample.framed)
			return usable + "no frame to compare";
		return usable + std::to_string(matching_points(sample, launcher)) + " show the game" + (sample.scaled ? " (scaled)" : "");
	}

	bool screen_confirmed(const screen_sample& sample, const screen_sample* launcher)
	{
		return matching_points(sample, launcher) >= enough_to_show;
	}

	screen_verdict judge_screen(const screen_sample* launcher, const screen_sample& first, const screen_sample& latest,
		bool own_window)
	{
		if (screen_confirmed(first, launcher) || screen_confirmed(latest, launcher))
			return screen_verdict::confirmed;
		if (screen_shows_background(first) && screen_shows_background(latest))
			return screen_verdict::launcher_background;
		if (launcher && screen_shows_launcher(*launcher, first, own_window) && screen_shows_launcher(*launcher, latest, own_window))
			return screen_verdict::launcher_unchanged;
		if (screen_frozen(first, latest))
			return screen_verdict::frozen;
		return screen_verdict::undecided;
	}

	screen_verdict judge_screen(const screen_sample* launcher, const screen_sample& first, const screen_sample& previous,
		const screen_sample& latest, bool own_window)
	{
		const auto verdict = judge_screen(launcher, first, latest, own_window);
		return verdict != screen_verdict::undecided ? verdict : judge_screen(launcher, previous, latest, own_window);
	}

	bool frame_fits_window(std::uint32_t frame_width, std::uint32_t frame_height, long client_width, long client_height)
	{
		const auto about = [](long long a, long long b)
		{
			return a - b <= frame_size_slack && b - a <= frame_size_slack;
		};
		return frame_width && frame_height && about(frame_width, client_width) && about(frame_height, client_height);
	}

	screen_schedule schedule_after_undecided(std::uint64_t since_first, int taken, bool passed)
	{
		if (passed)
			return {false, since_first + screen_recheck_sample_ms <= screen_undecided_ms + screen_recheck_ms ? screen_recheck_sample_ms : 0};
		// Two samples at least: one alone cannot show a game that moves.
		if (since_first >= screen_undecided_ms && taken >= 2)
			return {true, screen_recheck_sample_ms};
		return {false, screen_sample_ms};
	}
} // namespace pbd::game_host
