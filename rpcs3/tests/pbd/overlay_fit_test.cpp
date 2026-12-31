#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_control_bar.h"
#include "Emu/PBD/core/display/pbd_overlay_fit.h"
#include "Emu/PBD/core/match/pbd_set_notices_layout.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

using pbd::test::check;

namespace
{
	namespace canvas = pbd::overlay_canvas;
	using pbd::display_shape::shape;
	using pbd::practice::panel_rect;

	constexpr std::array lines{canvas::head_line, canvas::select_line, canvas::band_line, canvas::watch_line, canvas::toast_line, canvas::turn_line, canvas::join_line,
		canvas::search_line, canvas::menu_line, canvas::history_line, canvas::readout_line, canvas::foot_line};

	bool near(float a, float b) noexcept
	{
		return std::abs(a - b) < .01f;
	}

	panel_rect placed(const canvas::fit& fit, const panel_rect& rect) noexcept
	{
		return {fit.x(rect.x), fit.y(rect.y), rect.w * fit.scale, rect.h * fit.scale};
	}

	// The game's own 4:3 picture in Practice, as the canvas has it: life bars, names and rank plates over each half, the damage and
	// counter lines under them, the combo counter, the recording prompt and a replay's streak line. The arcade's bars and
	// plates stand higher and further out, inside the same rows.
	constexpr panel_rect top_hud{160.f, 0.f, 960.f, 150.f}, damage_lines{255.f, 128.f, 300.f, 70.f};
	constexpr panel_rect combo_counter{160.f, 200.f, 390.f, 270.f}, capture_prompt{880.f, 612.f, 225.f, 56.f}, streak{160.f, 550.f, 960.f, 62.f};
	// Where the two fighters stand at the start of a round.
	constexpr panel_rect fighters{420.f, 200.f, 440.f, 420.f};
} // namespace

PBD_TEST(PbdOverlayFit, NothingMovesAtSixteenNinths)
{
	const auto view = canvas::shown(shape::wide);
	check(view.left == 0.f && view.width == 1280.f);
	for (const float line : lines)
	{
		const auto fit = canvas::across(shape::wide, line);
		check(fit == canvas::fit{});
		for (const float at : {0.f, 34.f, 176.3f, 606.f, 1252.f, 1280.f})
			check(fit.x(at) == at && fit.y(at) == at && fit.layout_x(at) == at && fit.layout_y(at) == at, "the same number, not a near one");
	}
}

PBD_TEST(PbdOverlayFit, AWholeLayoutLandsInsideTheFourThreePicture)
{
	const auto view = canvas::shown(shape::standard);
	check(view.left == 160.f && view.left + view.width == 1120.f, "the middle of the canvas, 4:3 at its full height");
	check(near(view.width / canvas::height, static_cast<float>(pbd::display_shape::standard_aspect)));
	for (const float line : lines)
	{
		const auto fit = canvas::across(shape::standard, line);
		check(near(fit.x(0.f), 160.f) && near(fit.x(1280.f), 1120.f) && near(fit.x(640.f), 640.f), "edge to edge, the middle in the middle");
		check(near(fit.y(line), line), "the held line keeps its height");
		check(fit.y(0.f) >= 0.f && fit.y(720.f) <= 720.f, "nothing leaves the picture's top or foot");
		check(near(fit.layout_x(fit.x(377.f)), 377.f) && near(fit.layout_y(fit.y(211.f)), 211.f));
	}
	// The notices of an online set have a 4:3 layout of their own, inside the same columns.
	for (const auto seen : {pbd::display_shape::view::ps3, pbd::display_shape::view::arcade})
	{
		const auto& picture = pbd::set_notices::layout::picture(shape::standard, seen);
		check(near(picture.left, view.left) && near(picture.right, view.left + view.width));
	}
}

PBD_TEST(PbdOverlayFit, PracticeReadoutsKeepClearOfTheFourThreeGame)
{
	using namespace pbd::practice;
	const auto readouts = canvas::across(shape::standard, canvas::readout_line), column = canvas::across(shape::standard, canvas::history_line),
			   foot = canvas::across(shape::standard, canvas::foot_line);
	const float rows_top = 166.f - 11.f, rows_height = 22.f * static_cast<float>(history_size);
	const panel_rect history = placed(column, {history_column.x, rows_top, history_column.w, rows_height});
	const float bar = foot.y(pbd::control_bar::top);
	for (std::size_t side = 0; side < 2; ++side)
	{
		const auto across = [&](const panel_rect& rect)
		{
			return side ? mirrored(rect) : rect;
		};
		const auto layout = place_panels(side, true, true, true, panels_bottom, shape::standard);
		const auto info = placed(readouts, *layout.attack_info), data = placed(readouts, *layout.frame_data);
		check(!info.overlaps(data) && info.y + info.h <= data.y && info.x == data.x, "Frame Data under Attack Info");
		for (const auto& rect : {info, data})
		{
			check(rect.x >= 160.f && rect.x + rect.w <= 1120.f && rect.y + rect.h <= bar, "in the picture, above the control bar");
			check(!rect.overlaps(across(history)) && !rect.overlaps(across(combo_counter)) && !rect.overlaps(capture_prompt) &&
				  !rect.overlaps(mirrored(capture_prompt)));
			check(!rect.overlaps(fighters), "no readout covers a fighter");
		}
		check(!history.overlaps(top_hud) && !history.overlaps(damage_lines) && !history.overlaps(fighters));
		// The tag stands between the damage lines and the first row.
		const float tag_top = column.y(control_tag_top(shape::standard)), tag_foot = column.y(control_tag_top(shape::standard) + 20.f);
		check(tag_top >= damage_lines.y - 2.f + damage_lines.h - 4.f && tag_foot <= history.y + 1.f);
		// The places do not depend on what else is shown.
		check(place_panels(side, false, true, false, panels_bottom, shape::standard).attack_info->x == layout.attack_info->x);
		const auto replay = placed(readouts, *place_panels(side, true, false, true, replay_bottom(shape::standard), shape::standard).frame_data);
		check(near(replay.y + replay.h, replay_panels_bottom) && !replay.overlaps(streak) && !replay.overlaps(across(history)) &&
			  !replay.overlaps(across(combo_counter)) && replay.x >= 160.f && replay.x + replay.w <= 1120.f);
	}
	check(replay_bottom(shape::wide) == replay_panels_bottom && control_tag_top(shape::wide) == 124.f, "16:9 as before");
}

PBD_TEST(PbdOverlayFit, BandsStandBetweenTheTimerAndTheFighters)
{
	// The bands under the timer (y 92..126, and the recording band's foot at 130) and the toasts (156..190).
	const auto band = canvas::across(shape::standard, canvas::band_line), toast = canvas::across(shape::standard, canvas::toast_line);
	check(band.y(92.f) >= 100.f && band.y(130.f) <= 130.01f, "under the 4:3 timer, which ends at about 100");
	check(toast.y(156.f) >= band.y(130.f) && toast.y(190.f) <= 200.f, "a toast under a band");
	// The round lamps end at about 128 in the PS3 view and 111 in the arcade's.
	const auto watch = canvas::across(shape::standard, canvas::watch_line);
	check(watch.y(92.f) >= 129.f && watch.y(126.f) <= toast.y(156.f), "a watch's band between the round lamps and a toast");
	const auto foot = canvas::across(shape::standard, canvas::foot_line);
	check(foot.y(pbd::control_bar::top) > 606.f, "the control bar under the readouts");
}

PBD_TEST(PbdOverlayFit, APointerFindsTheCanvasPointInEveryWindow)
{
	// A picture in a 16:9 window, in a 4:3 window and in a tall one: left, top, width and height in pixels.
	for (const auto& area : {canvas::picture_area{240.f, 0.f, 1440.f, 1080.f}, canvas::picture_area{0.f, 0.f, 1600.f, 1200.f},
			 canvas::picture_area{0.f, 180.f, 960.f, 720.f}})
	{
		const auto corner = canvas::under_pointer(shape::standard, area, area.left, area.top);
		check(corner && near(corner->x, 160.f) && near(corner->y, 0.f));
		const auto end = canvas::under_pointer(shape::standard, area, area.left + area.width, area.top + area.height);
		check(end && near(end->x, 1120.f) && near(end->y, 720.f));
		// A control of a fitted layout is where it is drawn.
		const auto menu = canvas::across(shape::standard, canvas::menu_line);
		const float px = area.left + (menu.x(56.f) - 160.f) * area.width / 960.f, py = area.top + menu.y(300.f) * area.height / 720.f;
		const auto at = canvas::under_pointer(shape::standard, area, px, py);
		check(at && near(menu.layout_x(at->x), 56.f) && near(menu.layout_y(at->y), 300.f));
	}
	const canvas::picture_area wide{0.f, 60.f, 1920.f, 1080.f};
	const auto at = canvas::under_pointer(shape::wide, wide, 960.f, 600.f);
	check(at && at->x == 640.f && at->y == 360.f);
	check(canvas::in_picture(wide, 0.f, 60.f) && !canvas::in_picture(wide, 1920.f, 60.f) && !canvas::in_picture(wide, 0.f, 59.f));
	const float none = std::numeric_limits<float>::quiet_NaN();
	check(!canvas::under_pointer(shape::wide, wide, none, 0.f) && !canvas::under_pointer(shape::wide, wide, 0.f, none));
	check(!canvas::under_pointer(shape::wide, {0.f, 0.f, 0.f, 720.f}, 0.f, 0.f) && !canvas::under_pointer(shape::wide, {0.f, 0.f, 1280.f, none}, 0.f, 0.f));
}
