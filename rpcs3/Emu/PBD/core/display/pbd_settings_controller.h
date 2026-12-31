#pragma once

#include "Emu/PBD/core/display/pbd_settings_model.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

// How the controller and the pointer move through the in-game Settings menu.
namespace pbd::settings_menu
{
	// This PC's controller, as pbd_local_pad_word() returns it.
	using word = pad_bits::word;
	using pad_bits::circle, pad_bits::cross, pad_bits::down, pad_bits::l3, pad_bits::left;
	using pad_bits::r3, pad_bits::right, pad_bits::select, pad_bits::start, pad_bits::up;
	// A slot button held this long while a row waits for its button cancels the wait.
	inline constexpr std::uint64_t hold_cancel_ms = 700;

	// The Button Layout's line while the keyboard is in use.
	inline constexpr std::string_view keyboard_notice = "Change keys in the launcher: Settings > Controls.";

	// Takes a controller and the Button Layout saved for it.
	void show_controller(model& m, std::string_view device);

	// Only an accepted device and layout may be saved with later changes.
	bool submit_controls(model& m);

	// The page in view.
	enum class page : std::uint8_t
	{
		top,
		settings,
		controls
	};

	// What a press asks of the window: new volume, apply video rows, close, navigate, or close and toggle recording.
	enum class effect : std::uint8_t
	{
		none,
		volume,
		strip,
		indicators,
		apply,
		close,
		navigate,
		controls,
		record,
		delay
	};

	// Navigation as in the Practice menu: Up/Down rows, Left/Right values, Cross opens, Circle or START closes.
	struct controller
	{
		bool open = false;
		// The page in view. The top level exists only when the menu opened on it (has_top); the settings page then goes back to it
		// instead of closing.
		page level = page::settings;
		bool has_top = false;
		// The top-level row with focus, as an entry value, not its position among the rows shown.
		std::uint32_t top_focus = 0;
		// Return to Launcher or Exit Game was chosen: the menu stays up saying so and takes no more input until this run ends.
		bool leaving = false;
		// A line for the help area in place of the focused row's help (the launcher could not be asked); cleared by the next press.
		std::string notice;
		std::uint32_t focus = 0;
		// The Controls page's focus.
		std::uint32_t controls_focus = 0;
		bool controls_only = false;
		// The Controls page was opened from an online set's top level, so Back returns there.
		bool controls_from_top = false;
		// A Button Layout row waiting for its button: buttons down when it started count only once released, and two
		// pressed together must both be released.
		struct capture_state
		{
			bool active = false, settle = false;
			word masked = 0, button = 0;
			std::uint64_t since = 0;
		};
		capture_state capture;
		bool dropdown = false;
		std::uint32_t option_focus = 0;
		// The press that opened the menu (Cross on Practice's Settings row) never also acts in it.
		bool release_required = false;
		word previous = 0;
		// A held direction repeats after 400 ms, every 90 ms, so Volume can sweep its range.
		word repeat = 0;
		std::uint64_t repeat_at = 0;
		// Bumped on every visible change, so the overlay rebuilds only when something moved.
		std::uint64_t revision = 1;

		row focused(const model& m) const noexcept
		{
			const auto rows = settings_rows(m);
			return rows[std::min<std::size_t>(focus, rows.size() - 1)];
		}
		entry chosen() const noexcept
		{
			return static_cast<entry>(std::min(top_focus, entry_count - 1));
		}
		// The top-level row with focus, as shown: a focus left on the recording row after clips stopped being able to record is
		// on Settings, the row above it; one on an Input Delay row that is hidden or locked is on Return to Game.
		entry focused_entry(const model& m) const noexcept;

		// `top`: open on the top level. It opens on Input Delay where this seat can change it, so one Left or Right changes it,
		// and otherwise on Return to Game, so a quick second press never leaves the run.
		void show(word held, bool top = false) noexcept;

		void hide() noexcept;

		// A shortcut changes the displayed and applied level without changing the launcher's baseline.
		void volume_key(model& m, int volume) noexcept;

		// The launcher could not be asked: the top level takes input again, on the row that was chosen, and says why.
		void cancel_leave(std::string why);

		effect poll(model& m, word held, std::uint64_t now_ms);

		effect press(model& m, word act);

		// The open list of a row's choices: Up/Down move, Cross chooses, Circle closes the list alone.
		effect press_list(model& m, row r, word act);

		// A choice made in the open list closes it. The challenge list and match indicators stay on their page.
		effect choose_option(model& m, row r, const option& o);

		// The Controls page: Up/Down move through the rows and wrap at either end, Left/Right change the controller on its row,
		// Cross makes an action's row wait for its button, resets the layout, or goes back.
		effect press_controls(model& m, word act);

		void focus_controls(std::uint32_t i) noexcept;

		// Cross on an action starts waiting for its button; without this PC's controller settings the layout cannot
		// change.
		effect start_capture(const model& m);
		effect poll_capture(model& m, word held, std::uint64_t now_ms);
		effect settle_capture();
		effect finish_capture(std::string said, effect result = effect::none);
		effect choose_slot(model& m, std::string_view action, word bit);
		effect clear_action(model& m, std::string_view action);
		effect reset_layout(model& m);

		effect step(model& m, row r, bool forward);

		// Top level navigation. The focus stops at either end instead of wrapping, so one Up from Return to Game never
		// lands on Exit Game.
		effect press_top(model& m, word act);

		// A top-level row: Return to Game closes, Settings opens the settings page, the recording row closes and starts or stops
		// a recording, the last two ask the launcher to end this run.
		effect pick(entry e);

		// Leaving the settings page: up to the top level when the menu opened there (the video rows apply as on a close),
		// otherwise out of the menu.
		effect back_out() noexcept;

		// Cross: a value row opens its choices on the one in effect; Close (Back under the top level) leaves the page.
		effect activate(model& m, row r);

		effect close() noexcept;

		// The pointer in canvas units: hovering moves the focus, a click acts as Cross does (or presses the Volume arrows). While a
		// list is open only its options answer, and a click outside it closes it without a change.
		effect pointer_controls(model& m, float x, float y, bool click);
		effect pointer_top(model& m, float x, float y, bool click);
		effect pointer_dropdown(model& m, row r, float x, float y, bool click);
		effect pointer(model& m, float x, float y, bool click);

		// The wheel moves the focus (or the highlighted option) as Up/Down do.
		effect wheel(model& m, bool toward_top)
		{
			return press(m, toward_top ? up : down);
		}

		// A right click goes back as Circle does: out of an open list, then up to the top level, then out of the menu.
		effect back(model& m)
		{
			return press(m, circle);
		}
	};
} // namespace pbd::settings_menu
