#pragma once

#include "Emu/PBD/core/replay/pbd_replay_viewer_presentation.h"

namespace pbd::replay_viewer
{
	// Presentation model for the overlay. Row n of a page is controller choice n (plus `first` on the round list), so a
	// drawn row and the pad choice it represents can never disagree.
	enum class tone : std::uint8_t
	{
		plain,
		default_value,
		changed
	};
	struct menu_row
	{
		std::string label, value, help;
		tone value_tone = tone::plain;
	};
	struct menu_view
	{
		enum class shape : std::uint8_t
		{
			none,
			list,
			dialog
		};
		shape kind = shape::none;
		std::string title;                  // list: the page title; dialog: the question
		std::array<std::string, 2> lines{}; // dialog body lines
		std::array<menu_row, max_menu_rows> rows{};
		std::uint32_t count = 0, focus = 0, first = 0;
		std::string note; // drawn in place of rows on a page that has none
	};
	menu_view menu_layout(const snapshot& s);

	// Control bar entries. Keys use the overlay's glyph tokens ("{a}+{b}" is a chord, "{a}/{b}" a pair); only actions that
	// work in the current state are listed. Entries with a pointer target are clickable.
	struct prompt
	{
		std::string keys, label;
		std::uint32_t pointer = pointer_none;
	};
	struct prompt_list
	{
		std::array<prompt, 8> items{};
		std::uint32_t count = 0;
		void add(std::string keys, std::string label, std::uint32_t pointer = pointer_none)
		{
			if (count < items.size())
				items[count++] = {std::move(keys), std::move(label), pointer};
		}
	};
	prompt_list prompts(const snapshot& s, const menu_view& view);

	// The help line above the control bar: the focused row's description, or what to do while control is armed.
	std::string help_line(const snapshot& s, const menu_view& view);

	// The bottom-right readout while the replay runs ("1x, Round 2, 0:34" with dot separators, led by "Paused" while paused).
	std::string status_line(const snapshot& s);

	// What the replay HUD draws in a view (pbd_watch_view.h). The take-control badge, the fast-forward band, menus and dialogs
	// draw in every view, and an open menu or dialog brings the bar with it. While the bar is hidden, a fighter ready to take
	// still shows its help line, and a leave hold its countdown.
	struct hud_parts
	{
		bool strip = false;   // Overlay: the names and the set score
		bool history = false; // Controls: the command histories and frame data
		bool paused = false;  // Controls: the paused mark
		bool bar = false;     // Controls: the scrim, the help line, the control bar and its readout
		bool help = false;    // the help line alone
		bool leave = false;   // the leave countdown alone
		bool operator==(const hud_parts&) const = default;
	};
	hud_parts parts(const snapshot& s, const menu_view& menu, pbd::watch_view::view v, bool leaving);

	// The take-control tag beside the controlled side's history column. Empty when no side is controlled.
	std::string badge_text(const snapshot& s);
} // namespace pbd::replay_viewer
