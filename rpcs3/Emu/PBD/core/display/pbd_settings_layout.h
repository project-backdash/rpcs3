#pragma once

#include "Emu/PBD/core/display/pbd_settings_model.h"
#include "Emu/PBD/core/match/pbd_set_notices_layout.h"
#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"

#include <algorithm>
#include <cstdint>

// Where the in-game Settings menu's rows are on the 1280 x 720 canvas, for the drawing and the pointer. All but an online set's
// own rows are placed with the menu (pbd::overlay_canvas::menu_line).
namespace pbd::settings_menu
{
	// The list column of the Practice menu's panel, with Close set apart from the settings.
	inline constexpr float list_left = pbd::practice::menu_list_left, list_width = pbd::practice::menu_list_width, list_top = 160.f;
	inline constexpr float row_height = pbd::practice::menu_row_height, row_pitch = 30.f, close_gap = 16.f;
	inline constexpr float timing_x = 640.f, value_centre = pbd::practice::menu_value_centre, value_width = 300.f, option_pitch = 30.f;

	struct rect
	{
		float x = 0, y = 0, w = 0, h = 0;
		bool contains(float px, float py) const noexcept
		{
			return w > 0 && h > 0 && px >= x && py >= y && px < x + w && py < y + h;
		}
	};

	inline float row_top(std::uint32_t i, std::uint32_t count = std::uint32_t{practice_rows.size()}) noexcept
	{
		return list_top + row_pitch * static_cast<float>(i) + (i + 1 == count ? close_gap : 0.f);
	}

	inline rect row_rect(std::uint32_t i, std::uint32_t count = std::uint32_t{practice_rows.size()}) noexcept
	{
		return {list_left, row_top(i, count), list_width, row_height};
	}

	// The Controls page layout: the controller header, fifteen action rows and two command rows, fitting without
	// scrolling.
	inline constexpr float layout_width = 400.f, layout_left = list_left + (list_width - layout_width) / 2.f;
	inline constexpr float layout_head = 26.f, layout_pitch = 24.f, layout_rule = 2.f, layout_button_width = 112.f;

	inline rect controls_rect(std::uint32_t i) noexcept
	{
		if (i == 0)
			return {layout_left, list_top, layout_width, layout_head};
		const std::uint32_t line = std::min(i, controls_count - 1) - 1;
		const float top = list_top + layout_head + layout_pitch * static_cast<float>(line) + (i >= controls_reset ? layout_rule : 0.f);
		return {layout_left, top, layout_width, layout_pitch};
	}

	// The first row that ends this run; it and the rows after it sit apart from those above (entry_top).
	inline constexpr std::uint32_t first_leaving_entry = static_cast<std::uint32_t>(entry::launcher);
	inline constexpr std::uint32_t leaving_entries = entry_count - first_leaving_entry;
	// The top level's shown rows (`count` of them) in the same list column, the two that end this run set apart below those that
	// stay in the game, as Close is on the settings page.
	inline float entry_top(std::uint32_t i, std::uint32_t count) noexcept
	{
		return list_top + row_pitch * static_cast<float>(i) + (i + leaving_entries >= count ? close_gap : 0.f);
	}

	inline rect entry_rect(std::uint32_t i, std::uint32_t count) noexcept
	{
		return {list_left, entry_top(i, count), list_width, row_height};
	}

	// An online set's rows where the set panels draw theirs: name plates on this player's side (0 left, 1 right).
	inline rect online_entry_rect(std::uint32_t i, std::uint32_t side) noexcept
	{
		namespace at = pbd::set_notices::layout;
		return {at::picture().from_side(side != 0, at::menu_x, at::row_w), at::between_rows_top + at::row_h * static_cast<float>(i), at::row_w, at::row_h};
	}

	inline float delay_centre(float plate_x, std::uint32_t side) noexcept
	{
		return side ? plate_x + 64.f : plate_x + pbd::set_notices::layout::row_w - 64.f;
	}

	// Leave the number and the label outside the targets, even on the mirrored plate.
	inline rect delay_arrow_rect(const rect& plate, std::uint32_t side, bool forward) noexcept
	{
		const float x = delay_centre(plate.x, side);
		return {x + (forward ? 13.f : -47.f), plate.y, 34.f, plate.h};
	}

	// The focused Volume row's < and > around its number.
	inline rect stepper_rect(bool forward) noexcept
	{
		const float top = row_top(static_cast<std::uint32_t>(row::volume));
		return forward ? rect{value_centre + 20.f, top, 34.f, row_height} : rect{value_centre - 54.f, top, 34.f, row_height};
	}

	// Top of a row's open option stack: the option in effect lines up with its row where the panel allows.
	inline float stack_top(const model& m, row r, std::uint32_t count)
	{
		const auto current = chosen_index(m, m.current, r);
		const auto rows = settings_rows(m);
		const auto position = static_cast<std::uint32_t>(std::find(rows.begin(), rows.end(), r) - rows.begin());
		float top = row_top(position, static_cast<std::uint32_t>(rows.size()));
		if (r == row::online_strip)
		{
			const auto entries = shown_entries(m);
			const auto at = static_cast<std::uint32_t>(std::find(entries.begin(), entries.end(), entry::online_strip) - entries.begin());
			top = entry_top(at, static_cast<std::uint32_t>(entries.size()));
		}
		return pbd::practice::dropdown_top(top, current < count ? current : 0, count);
	}

	inline rect option_rect(float top, std::uint32_t j) noexcept
	{
		return {pbd::practice::menu_stack_left, top + option_pitch * static_cast<float>(j), pbd::practice::menu_stack_width, option_pitch};
	}
} // namespace pbd::settings_menu
