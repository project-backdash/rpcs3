#pragma once

#include "Emu/PBD/core/replay/pbd_replay_viewer_model.h"

namespace pbd::replay_viewer
{
	struct controller
	{
		page menu = page::none;
		std::uint32_t choice = 0, take_choice = 0;
		// A page opened from an Options row goes back to that row on Circle; a page its own button opened closes.
		page parent = page::none;
		std::uint32_t parent_choice = 0;
		bool frame_panel = false;
		std::array<bool, 2> history_sides{false, false}; // whose command history is shown
		bool release_required = true;                    // Also applies on initial replay open.
		word previous = 0;
		bool hud_previous = false; // the HUD button at the last poll: a press is a fresh one
		pbd::replay_takeover::phase previous_takeover = pbd::replay_takeover::phase::watching;
		bool menu_was_paused = false;
		bool modifier_owned = false;
		bool display_tap_pending = false;
		// A stick click down when control started (it took control) is no fight input until it is let go.
		word clicks_withheld = 0;
		pbd::replay_rewind::repeat seek_repeat{};

		void barrier(word held) noexcept;
		void open(page next, word held, bool paused, std::uint32_t focus = 0) noexcept;
		void enter(page next, word held, std::uint32_t focus = 0) noexcept;
		void shut(word held) noexcept;
		// The whole menu closes; a replay that was playing when it opened plays again.
		action close(word held, const context& c) noexcept;
		// Circle: back to the Options row that opened this page, or out of the menu.
		action back(word held, const context& c) noexcept;
		action choose(option row, word held, const context& c) noexcept;

	private:
		void observe_takeover(word held, const context& c) noexcept;
		action poll_prompt(word pressed) noexcept;
		action poll_menu(word held, word pressed, const context& c) noexcept;
		action poll_controlled(word held, word pressed, const context& c) noexcept;

		// Watching or paused with nothing open. Up there is the HUD button's only job, and only D-pad Up is the button: the
		// stick's Up in the same word never cycles the view.
		action poll_playback(word held, word pressed, bool hud_pressed, const context& c) noexcept;

	public:
		action poll(word held, const context& c) noexcept;

		// A click reuses the same menu activation as the pad. Its confirm never becomes a guest input or a second held press.
		action pointer(std::uint32_t row, const context& given, word held) noexcept;
	};
} // namespace pbd::replay_viewer
