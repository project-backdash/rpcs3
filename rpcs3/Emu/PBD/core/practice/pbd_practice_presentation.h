#pragma once

#include "Emu/PBD/core/display/pbd_overlay_fit.h"
#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"
#include "Emu/PBD/core/practice/pbd_practice_indicators.h"

namespace pbd::practice
{
	// Practice's in-game move list as the renderer draws it: the rows in view, each a category
	// title or a move with its command and whether it is on, the highlighted one, and the line saying what the list is for.
	inline constexpr std::size_t move_list_lines = 14;
	struct move_list_line
	{
		std::string name, command;
		bool header = false, selectable = false, on = false, focus = false;
		// The command in arrow and button glyph tokens, drawn instead of its text when it fits.
		std::string glyphs;
	};
	struct move_list_panel
	{
		bool open = false;
		// What the moves are for ("Dummy Action 3"), how many are on, and where the highlighted move is ("12 / 140").
		std::string title, detail, position, help;
		std::array<move_list_line, move_list_lines> lines{};
		std::uint32_t count = 0;
		bool more_above = false, more_below = false;
	};

	struct snapshot
	{
		bool active = false;
		bool hud_visible = false;
		display_settings displays;
		// The fresh (never re-executed) boundary that published this view was about to run a Practice fight step
		// (practice_fight). False through loading, a K.O. or the stock selection, so the panels never cover them.
		bool fight_live = false;
		bool native_menu = false;
		std::uint64_t menu_generation = 0;
		std::uint32_t mouse_context = 0, mouse_row_base = 0;
		std::uint64_t mouse_emulation = 0;
		std::uint64_t mouse_revision = 0;
		bool mouse_pages = false;
		// The open menu supplies its category. Clearing the display at session end needs no title.
		std::string section;
		std::array<history, 2> inputs{};
		std::array<feedback, 2> fighters{};
		// Toast title and optional detail separated by a tab; both may carry {glyph} tokens.
		std::string toast;
		// Pause menu contents: categories, the one in use, the header and the control bar.
		std::array<std::string, max_pages> pages{};
		std::uint32_t page = 0;
		// The rail has focus: its current item carries the focus bar and the help line describes that category. With the
		// list focused, the current item keeps only the gold underline.
		bool rail_focus = false;
		std::string rail_help;
		std::string header;
		menu_layout layout = menu_layout::list;
		// The dialog's message, centred above its options.
		std::string dialog_title;
		prompt_bar menu_prompts{};
		dropdown menu_dropdown{};
		// A Yes / No question stacked over the list (Restore Defaults, Character Selection, Stage Selection, Exit Practice).
		confirm_dialog confirm{};
		// The move list, open over the menu to choose a Dummy Action's move or a reaction's moves.
		move_list_panel move_list{};
		// Hotkey legend drawn as one line of glyph groups under the list (Restart Settings' in-game restart chords).
		prompt_bar list_legend{};
		// In-game control bar and the dummy's recording or playback state for the top-centre band.
		prompt_bar prompts{};
		dummy_state dummy = dummy_state::idle;
		std::uint32_t dummy_frames = 0;
		std::string dummy_slot;
		punish::indicators indicators;
	};

	// The Display Settings displays the fight shows: each row's own choice, all off while Training Overlay is Hide. The
	// recording band, toasts and notices are not among them, so recording and errors still show.
	struct fight_displays
	{
		std::array<bool, 2> command_history{};
		bool attack_info = false, frame_data = false, control_hints = false, movement_streaks = false;
		friend constexpr bool operator==(const fight_displays&, const fight_displays&) = default;
	};
	fight_displays shown_displays(const snapshot& view) noexcept;

	struct shared_state
	{
		std::mutex mutex;
		snapshot current;
	};

	shared_state& state();
	void publish(const snapshot& value);
	snapshot load();

	// Whether Practice's own menu is open, without copying the fight's whole view.
	struct menu_state
	{
		bool open = false;
		std::uint64_t generation = 0;
	};
	menu_state open_menu();
	bool requested() noexcept;

	// Sample the mapped game masks once per advancing boundary, after Practice has consumed its own chords. Repeated callbacks and
	// host pause polls do not add held frames. Restart clears both the history and boundary identity before its first live sample.
	class history_tracker
	{
	public:
		void reset() noexcept;
		bool sample(std::uint64_t boundary, const std::array<std::uint16_t, 2>& masks, bool advancing = true) noexcept;

		bool sample(std::uint64_t boundary, const std::array<std::uint32_t, 2>& masks, bool advancing = true) noexcept
		{
			return sample(boundary, std::array<std::uint16_t, 2>{static_cast<std::uint16_t>(masks[0]), static_cast<std::uint16_t>(masks[1])}, advancing);
		}

		const std::array<history, 2>& inputs() const noexcept
		{
			return m_inputs;
		}

	private:
		std::optional<std::uint64_t> m_boundary;
		std::array<history, 2> m_inputs{};
	};

	// Attack Info lines where the game has the fact; the first line is the session's damage since the last restart.
	std::array<panel_line, attack_info_lines> attack_info_text(const feedback& value);

	// Where Attack Info and Frame Data sit on the 1280x720 canvas: along the bottom, clear of the stock HUD and the
	// command history.
	struct panel_rect
	{
		float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
		constexpr bool overlaps(const panel_rect& other) const noexcept
		{
			return x < other.x + other.w && other.x < x + w && y < other.y + other.h && other.y < y + h;
		}
	};
	// The bottom edge clears the game's Practice prompt below (y 615 on), with the row pitch that still fits six Attack Info
	// rows under the combo counter.
	inline constexpr float panel_width = 224.f, panel_pitch = 21.f, panel_inset = 4.f, panel_gap = 6.f, panels_bottom = 606.f;
	// Replays also draw the game's WINS streak below y 550 on both sides.
	inline constexpr float replay_panels_bottom = 534.f;
	// A 4:3 picture is narrower than both panels beside the history, and its fighters stand where the second would. There Frame
	// Data stands under Attack Info at the picture's edge, below the history, with closer rows that keep the pair under the
	// game's combo counter. These places are the layout's, before the readouts are fitted to the picture (pbd_overlay_fit.h).
	inline constexpr float stacked_x = 34.f, stacked_pitch = 19.f, stacked_gap = 2.f;
	constexpr float replay_bottom(display_shape::shape picture) noexcept
	{
		return overlay_canvas::across(picture, overlay_canvas::readout_line).layout_y(replay_panels_bottom);
	}
	// The top of the tag naming the player this one controls: over the command history, which stands lower at 4:3.
	constexpr float control_tag_top(display_shape::shape picture) noexcept
	{
		return picture == display_shape::shape::standard ? 136.f : 124.f;
	}
	// The command history column on the left (P1's side); the right side mirrors it.
	inline constexpr panel_rect history_column{34.f, 150.f, 120.f, 360.f};
	inline constexpr panel_rect mirrored(const panel_rect& rect) noexcept
	{
		return {1280.f - rect.x - rect.w, rect.y, rect.w, rect.h};
	}
	struct panel_layout
	{
		std::optional<panel_rect> attack_info, frame_data;
	};
	panel_layout place_panels(std::size_t side, bool history_shown, bool attack_info, bool frame_data, float bottom = panels_bottom,
		display_shape::shape picture = display_shape::shape::wide) noexcept;
	panel_rect panel_line_rect(const panel_rect& panel, std::size_t line, std::size_t lines) noexcept;

	// The latest move's startup and frame advantage on block, hit or whiff; contacts without a plain advantage show
	// their label, drawn beside "Advantage" when the text is long.
	std::array<panel_line, frame_data_lines> frame_data_text(const feedback& value);
} // namespace pbd::practice
