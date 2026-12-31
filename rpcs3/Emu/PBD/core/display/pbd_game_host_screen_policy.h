#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace pbd::game_host
{
	// The on-screen check (pbd_game_host_screen_check.cpp). After each show the window thread reads the composed desktop at 16
	// points of the game's client area and the colours of the image the game presented there, overlays included
	// (VKPresent.cpp). Window state alone cannot tell a shown game from one composed under the launcher's own page, so only
	// this check lets the visible answer say OK. Only positive evidence fails it; anything short of that is inconclusive.
	constexpr std::uint32_t screen_points = 16;
	// The launcher window's background, shown where neither its page nor the game is drawn (docs/design/game-hosting.md).
	// Both programs must use the same colour.
	constexpr std::uint32_t launcher_background = 0x140608;
	// Timing of a check, in milliseconds. Its first sample comes this long after the show, then one every sample interval
	// while nothing is decided; after `screen_undecided_ms` from the first sample it passes as inconclusive, and a slow
	// re-check samples every `screen_recheck_sample_ms` for `screen_recheck_ms` more, as the launcher hides its page then
	// and a game composed under it shows the launcher's background from then on.
	constexpr std::uint64_t screen_first_sample_ms = 300, screen_sample_ms = 500, screen_undecided_ms = 6500;
	constexpr std::uint64_t screen_recheck_sample_ms = 2000, screen_recheck_ms = 20000;
	// The renderer answers a sample's request with its next presented image; past this, the screen is judged alone.
	constexpr std::uint64_t screen_answer_ms = 250;
	// A sample waits for the player to be in front of the game and for a surface refresh to settle, for as long as those
	// last. In the game window a check still undecided this long after its show passes as inconclusive however its
	// samples went, as one whose samples ran out does (they end by about then when nothing holds them): nothing follows from
	// a verdict there but the log. In the launcher window the check waits for its samples, as a picture found missing there
	// moves into a window of its own.
	constexpr std::uint64_t screen_decision_ms = 8000;

	bool screen_check_overdue(bool own_window, std::uint64_t since_show, bool passed);

	// The game window is shown, in front and on a monitor, and its on-screen check has not decided yet: the visible
	// answer says so, and the launcher waits for the check, which decides within screen_decision_ms of the show, rather than
	// offer its way out to a player who may be playing.
	bool screen_check_pending(bool own_window, bool window_verified, bool screen_passed);

	struct screen_sample
	{
		std::array<std::uint32_t, screen_points> screen{}; // 0xRRGGBB read from the composed desktop
		std::array<std::uint32_t, screen_points> frame{};  // 0xRRGGBB the game presented there, when `framed`
		std::uint32_t usable = 0;                          // a bit per point: the window there is the game's or the launcher's
		bool framed = false;
		// The frame's image is not the client size (frame_fits_window), and nothing reports how it reaches the window, so
		// its points are read twice (pbd::screen_check::client_x): in `screen` where the image shown at its own size from the
		// client's top left has them, and in `stretched` where a stretch over the client area has them. Either reading can
		// confirm the game. As the mapping is assumed, such a sample never counts toward a frozen screen, and toward the
		// launcher still shown only in the launcher window (screen_shows_launcher).
		bool scaled = false;
		std::array<std::uint32_t, screen_points> stretched{};
	};

	enum class screen_verdict
	{
		undecided,           // no evidence either way: passes as inconclusive once the samples run out
		confirmed,           // the screen shows the game's frame
		launcher_background, // the launcher window's background shows where the game draws
		launcher_unchanged,  // the screen still shows what the launcher showed before the game was shown
		frozen,              // the screen stays the same while the game's frames change
		forced_hidden,       // the contract's screenCheck asked for the hidden verdict (diagnostic builds only)
	};

	bool screen_hidden(screen_verdict verdict);
	std::string_view screen_verdict_name(screen_verdict verdict);

	// The largest difference of one channel.
	int colour_distance(std::uint32_t a, std::uint32_t b);

	// Brighter than the launcher's dark page and near black: a colour that tells the game's picture apart.
	bool colour_distinct(std::uint32_t colour);

	// What one sample found, as the log tells it: numbers of points, never a colour, since a covered point can hold what
	// another program shows. `launcher` is the screen read just before the show, when it could be read.
	std::string describe_sample(const screen_sample& sample, const screen_sample* launcher);

	// The screen shows the game's frame at enough points whose colour the launcher's own view did not already have there; a
	// scaled sample in either of its readings.
	bool screen_confirmed(const screen_sample& sample, const screen_sample* launcher);

	// The verdict on two samples of one show. `launcher` is the screen read just before the show, when it could be read;
	// `own_window`: the game draws in a window of its own, not in the launcher window. Evidence that the game is shown wins
	// over evidence that it is not.
	screen_verdict judge_screen(const screen_sample* launcher, const screen_sample& first, const screen_sample& latest,
		bool own_window = false);

	// The verdict after the latest sample: against the show's first sample, whose long gap shows a game that moves, then
	// against the one before it, which follows the screen once the launcher has hidden its page.
	screen_verdict judge_screen(const screen_sample* launcher, const screen_sample& first, const screen_sample& previous,
		const screen_sample& latest, bool own_window = false);

	// The presented image belongs to the window when its size is the client size, give or take the slack; an image of any
	// other size is compared scaled (screen_sample::scaled).
	bool frame_fits_window(std::uint32_t frame_width, std::uint32_t frame_height, long client_width, long client_height);

	// What follows a sample that decided nothing. `since_first`: ms since the check's first sample; `taken`: samples so far;
	// `passed`: the check has already passed as inconclusive and only re-checks. `next_ms` 0 ends the check.
	struct screen_schedule
	{
		bool pass = false; // pass as inconclusive now
		std::uint64_t next_ms = 0;
	};

	screen_schedule schedule_after_undecided(std::uint64_t since_first, int taken, bool passed);
} // namespace pbd::game_host
