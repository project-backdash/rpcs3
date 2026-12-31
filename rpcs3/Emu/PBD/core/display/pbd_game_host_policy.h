#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace pbd::game_host
{
	bool fullscreen_key(bool f11, bool modified);

	// Shift+F11 is the player's own way out of a game that runs while its picture does not reach the screen: the game moves
	// into a window of its own, or, already there, the launcher offers to show it again or close it. Ctrl and Alt with F11
	// stay with recorders and overlays.
	bool escape_key(bool f11, bool shift, bool other_modifiers);
	bool can_show_frame(bool first_frame, bool presentation_allowed);

	struct window_visibility
	{
		bool exists = false;
		bool visible = false;
		bool minimized = false;
		bool cloak_known = false;
		bool cloaked = false;
		bool on_screen = false;
		bool foreground = false;

		bool verified() const
		{
			return exists && visible && !minimized && cloak_known && !cloaked && on_screen && foreground;
		}
	};

	// What the launcher asks of the game window, and what the window asks of itself. The numbers travel in the window's
	// control_message on Windows.
	enum class control : int
	{
		none = 0,
		close = 1,
		resize = 2,
		launcher = 3, // hide the game: the launcher is to be seen
		game = 4,     // show the game
		visible = 5,  // answer whether the player sees the game
		recover = 6,
		toggle_fullscreen = 7, // the window's own F11; it never comes from the launcher
		escape = 8,
		audio = 9,
		strip = 10
	};

	// The visible answer. A game not yet confirmed says whether the player is in front of it (its window, or the launcher it
	// is drawn in or owned by): the launcher, not focused while a game window is in front, offers its way out only to a
	// player who is looking. A game whose on-screen check has not decided yet in its own window, shown and in front, says so
	// (screen_check_pending): the launcher waits for the check then. Older launchers read any answer but OK and NO as a
	// refusal, which they treat as NO.
	std::string_view control_response(control action, bool accepted, bool verified_visible = false, bool player_in_front = false,
		bool check_pending = false);

	// A recovery the launcher asks for while the on-screen check runs on a window that is shown, in front and on a monitor
	// does nothing: the check decides then, and a recovery would restore, move and shrink a launcher window that is fine.
	bool recovery_skipped(bool screen_checking, bool window_verified);

	// How a recovery puts the launcher window back: restored only when minimized or hidden, moved only when no monitor shows
	// it, and never moved or resized when maximized or full screen.
	struct window_repair
	{
		bool restore = false;
		bool reposition = false;
	};

	window_repair plan_window_repair(bool minimized, bool hidden, bool on_a_monitor, bool maximized, bool full_screen);

	// When a game in its own window takes the keyboard back from the launcher that owns it. Taking it activates the game's
	// window, which cancels a drag or resize of the launcher by its frame and closes its window menu; so it waits while the
	// launcher's thread moves, sizes or shows a menu and while a mouse button is down.
	enum class hand_back
	{
		none, // the game is in front already, or the player is in another program
		now,
		later, // asked again on the window thread's next pass
	};

	hand_back plan_hand_back(bool game_in_front, bool launcher_in_front, bool launcher_busy, bool button_down);

	// Window class and adapter names for one log line: printable ASCII without the line's own separators.
	std::string printable_ascii(std::wstring_view text);

	struct audio_control
	{
		int volume = 0;
		bool muted = false;
		std::uint32_t revision = 0;
	};
	struct strip_control
	{
		std::string_view choice;
		std::uint32_t revision = 0;
	};

	// A returned strip choice borrows request. Consume it before reusing the command buffer.
	// One command of the launcher: "PBD1 <token> <command>", at most 127 bytes and ended by a newline. The token is the one
	// this game was started with, and no command ends a process.
	control parse_control(std::string_view request, std::uint32_t token, audio_control* audio = nullptr, strip_control* strip = nullptr);
} // namespace pbd::game_host
