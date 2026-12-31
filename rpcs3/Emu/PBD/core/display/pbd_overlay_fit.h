#pragma once

#include "Emu/PBD/core/display/pbd_display_shape.h"

#include <cmath>
#include <optional>

// How PBD's overlays, laid out on a 1280 x 720 canvas, meet the picture the player sees. The canvas always has the picture's
// full height. A 16:9 picture shows all of it; a 4:3 picture shows its middle 960 units, whatever the window's shape, and cuts
// the rest. A layout made for 4:3 keeps inside those units. Every other layout is drawn at 3/4 of its size, so its whole width
// is in view, and holds one line of the canvas in place: the foot of the screen, the bottom of the readouts, and so on.
namespace pbd::overlay_canvas
{
	using display_shape::shape;

	inline constexpr float width = 1280.f, height = 720.f;

	// The columns of the canvas a picture shows.
	struct columns
	{
		float left, width;
	};
	constexpr columns shown(shape picture) noexcept
	{
		return picture == shape::standard ? columns{160.f, 960.f} : columns{0.f, width};
	}

	// A layout's place on the canvas. Nothing moves at 16:9.
	struct fit
	{
		float scale = 1.f, left = 0.f, top = 0.f;

		constexpr float x(float layout_x) const noexcept
		{
			return left + layout_x * scale;
		}
		constexpr float y(float layout_y) const noexcept
		{
			return top + layout_y * scale;
		}
		// The point of the layout at a point of the canvas.
		constexpr float layout_x(float canvas_x) const noexcept
		{
			return (canvas_x - left) / scale;
		}
		constexpr float layout_y(float canvas_y) const noexcept
		{
			return (canvas_y - top) / scale;
		}
		// A rectangle or pointer target with x, y, width and height.
		template <typename Area>
		constexpr Area area(Area at) const noexcept
		{
			at.x = x(at.x);
			at.y = y(at.y);
			at.width *= scale;
			at.height *= scale;
			return at;
		}
		bool operator==(const fit&) const = default;
	};
	// The whole layout across the picture, with the canvas line `line` where the layout has it.
	constexpr fit across(shape picture, float line) noexcept
	{
		if (picture != shape::standard)
			return {};
		const auto view = shown(picture);
		const float scale = view.width / width;
		return {scale, view.left, line - line * scale};
	}

	// The lines the screens hold.
	inline constexpr float head_line = 0.f;      // the score strip, along the top edge
	inline constexpr float select_line = 52.f;   // the character select's countdown and costumes
	inline constexpr float band_line = 130.f;    // the foot of the bands under the timer
	inline constexpr float watch_line = 244.f;   // a watch's and a replay's bands: at 4:3 just under the game's round lamps
	inline constexpr float toast_line = 173.f;   // the toasts
	inline constexpr float turn_line = 188.f;    // the foot of the watcher's turn
	inline constexpr float join_line = 218.f;    // Versus's call to join
	inline constexpr float search_line = 235.f;  // the search line in play
	inline constexpr float menu_line = 360.f;    // menus and dialogs, about the middle
	inline constexpr float history_line = 376.f; // the command history: under the practice damage lines, over the readouts
	inline constexpr float readout_line = 606.f; // the bottom of Attack Info and Frame Data
	inline constexpr float foot_line = height;   // the control bar and what stands on it

	struct point
	{
		float x = 0.f, y = 0.f;
	};
	// Where the picture lies in the window, in the window's pixels.
	struct picture_area
	{
		float left = 0.f, top = 0.f, width = 0.f, height = 0.f;
	};
	// The canvas point under a window pixel, for every pointer. Nothing without a picture or for a pixel that is no number.
	inline std::optional<point> under_pointer(shape picture, const picture_area& area, float x, float y) noexcept
	{
		if (!(area.width > 0.f) || !(area.height > 0.f))
			return std::nullopt;
		const auto view = shown(picture);
		const point at{view.left + (x - area.left) * view.width / area.width, (y - area.top) * height / area.height};
		if (!std::isfinite(at.x) || !std::isfinite(at.y))
			return std::nullopt;
		return at;
	}
	constexpr bool in_picture(const picture_area& area, float x, float y) noexcept
	{
		return x >= area.left && y >= area.top && x < area.left + area.width && y < area.top + area.height;
	}
} // namespace pbd::overlay_canvas
