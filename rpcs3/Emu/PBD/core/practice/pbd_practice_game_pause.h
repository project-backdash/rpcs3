#pragma once

// Who the game's pause belongs to in the Practice fight, and the presses that start and end it.

#include <cstdint>

namespace pbd::practice::controls
{
	bool pause_press_lost(bool injected, std::uint32_t injected_at, std::uint32_t boundary, bool readable, bool paused) noexcept;

	// The pause flag can stay set after the game resumes; a frame ran only when the game's frame counter moved.
	bool frame_ran(bool before_valid, std::uint32_t before, bool now_valid, std::uint32_t now) noexcept;
	bool native_paused(bool flag_paused, bool ran) noexcept;

	// The resume START Practice injects. Until the game runs the pause stays Practice's; an unanswered press is resent
	// up to resume_presses times, then the game's pause is taken over.
	inline constexpr std::uint32_t resume_retry_frames = 8, resume_presses = 3;
	struct resume_watch
	{
		enum class outcome
		{
			none,
			waiting,
			confirmed,
			resend,
			given_up
		};
		std::uint32_t sent_at = ~0u, presses = 0;

		bool in_flight() const noexcept
		{
			return sent_at != ~0u;
		}
		void sent(std::uint32_t boundary) noexcept;
		void clear() noexcept;
		// Once per boundary with the game's pause as read there (native_paused). wanted: Practice still wants the resume (its menu has not
		// reopened and no new pause was asked for). On resend the caller injects the press again and reports it with sent().
		outcome update(std::uint32_t boundary, bool readable, bool paused, bool wanted) noexcept;
	};

	// The game's pause in the Practice fight always belongs to Practice: the game's pause menu is never drawn there and the
	// game reads no controller while it is up. One boundary's view of it:
	struct pause_scene
	{
		bool fight = false;     // battle scene, the game's pause readable, none of the game's screens (Command List, selection) open
		bool flag = false;      // the game's pause flag as read, stale or not
		bool paused = false;    // native_paused
		bool game_menu = false; // the game's pause menu word is set
		bool menu = false;      // Practice's menu or the take's question is open
		bool requested = false; // a pause press is wanted or in flight
		bool resuming = false;  // a resume press is waiting to be sent or in flight
	};
	// The game's pause menu up with nothing in Practice having opened, shown or left it: a resume the game never took, or a
	// START that reached the game another way. The menu word keeps any other hold of the game's pause out of it.
	bool pause_unowned(const pause_scene& s) noexcept;
	// The game's pause menu is not painted while Practice owns the pause or is about to. The raw flag counts here: suppressing the
	// paint costs nothing while the game runs, and the flag shows a new pause one boundary before the counter can confirm it.
	bool claims_paint(const pause_scene& s, bool menu_shown) noexcept;
	// The game reads neutral controllers while the pause is Practice's or changing hands; Practice's own presses still reach it.
	bool claims_input(const pause_scene& s) noexcept;
	struct pause_takeover
	{
		std::uint32_t held = 0;

		bool update(bool unowned) noexcept;
	};

	// In the fight no controller's START is game input, whatever the menus or timing: one the game read before Practice saw
	// it would open the game's pause menu. Only Practice's injected pause and resume presses reach the game there.
	std::uint32_t fight_word(std::uint32_t word, bool fight) noexcept;
} // namespace pbd::practice::controls
