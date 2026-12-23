#pragma once

// A 4:3 picture whose game logic stays byte-identical to a 16:9 player's. The game keeps every value its logic reads at
// 16:9 (the screen words, the camera aspect, the display size); only presentation changes:
// - the 2D layout flag, which only layout code reads once the camera setup is handed 16:9;
// - the x scale of the HUD bar group, which is built on the stack and passed to the graphics library;
// - the graphics library's own copy of the projection matrix, never the game's;
// - the presenter, which shows the 1920x1080 picture in a 4:3 rectangle.
// See docs/design/display-shape.md.

#include "Emu/PBD/core/game/pbd_code_digest.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace pbd::display_shape
{
	enum class shape : std::uint8_t
	{
		wide,     // 16:9, as the game is configured
		standard, // 4:3
	};

	// PBD_DISPLAY_SHAPE: unset, empty or "16:9" is wide and "4:3" is standard. Anything else is no shape.
	inline constexpr std::string_view environment_name = "PBD_DISPLAY_SHAPE";
	constexpr std::optional<shape> parse(const char* text) noexcept
	{
		if (!text || !*text || std::string_view(text) == "16:9")
			return shape::wide;
		if (std::string_view(text) == "4:3")
			return shape::standard;
		return std::nullopt;
	}

	// This process's shape; an unreadable value is a launch error (pbd_function_hook_configuration.cpp) and presents wide.
	// Setup starts its captures without inherited switches and names 4:3 only for a 4:3 player's own checkpoints, which a
	// boot with the 4:3 layout flag lays out for 4:3 from the first character select on.
	inline shape requested() noexcept
	{
		static const shape value = parse(pbd::configuration::current().find(environment_name)).value_or(shape::wide);
		return value;
	}

	// The presented picture's aspect, for the presenter's output rectangle.
	inline constexpr double standard_aspect = 4.0 / 3.0;

	// A clip is encoded at the shape the player saw: 1280 x 720 for 16:9, 960 x 720 for 4:3, whose game draws its 4:3
	// picture across the 16:9 display buffer. Any player then plays the file back at that shape.
	struct clip_size
	{
		unsigned width, height;
	};
	constexpr clip_size encoded_clip(shape s) noexcept
	{
		return s == shape::standard ? clip_size{960, 720} : clip_size{1280, 720};
	}

	// A clip composes PBD's overlays over the display buffer the way the screen does: on the 16:9 area around the picture.
	// At 4:3 that area is 4/3 as wide as the buffer, which sits in its middle; the clip keeps only the buffer's columns.
	struct capture_canvas
	{
		unsigned width, buffer_left;
	};
	constexpr capture_canvas clip_canvas(shape s, unsigned buffer_width) noexcept
	{
		if (s != shape::standard)
			return {buffer_width, 0};
		const unsigned side = (buffer_width + 3) / 6;
		return {buffer_width + 2 * side, side};
	}

	// The display object: its manager keeps a weak handle (object, serial) at manager + 0xf4; the object holds the display
	// width at +0x54 and the layout flag at +0x69 (1 lays 2D screens out for 16:9, 0 for 4:3).
	inline constexpr std::uint32_t display_manager = 0x10622100;
	inline constexpr std::uint32_t display_handle = display_manager + 0xf4;
	inline constexpr std::uint32_t object_serial = 0xc, display_width = 0x54, layout_flag = 0x69;
	// Where the flag sits in this game (display object 0x10624680), for the region checks in the tests.
	inline constexpr std::uint32_t layout_flag_address = 0x10624680 + layout_flag;
	constexpr std::uint8_t layout_flag_value(shape s) noexcept
	{
		return s == shape::standard ? 0 : 1;
	}

	// The camera setup (0x816b0) loads the flag at 0x81704 and, on its 16:9 path, again at 0x81790; 0 or 2 picks the
	// 4/3 camera aspect, which reaches actor+0x6c8 in the combat state. A probe at the instruction after each load hands
	// it 1, so every player's camera is the 16:9 camera. r3 still holds the display object there.
	inline constexpr std::uint32_t camera_first_flag = 0x81708, camera_second_flag = 0x81794;
	inline constexpr code_digest::site<12> camera_code{
		{0x81700, 0x81704, 0x81708, 0x8170c, 0x81710, 0x81788, 0x8178c, 0x81790, 0x81794, 0x81798, 0x8179c, 0x817a0},
		code_digest::parse("2c4354e236b8cc5399976c47cce64659e7d3cf59c61a5ac432e26de5de74bcf1")};

	// The HUD rect scaler 0x132b18 scales x by display width / 1920 at 16:9. Its 4:3 branch puts height / 1080 in f10 just
	// before 0x132c70, while its 4:3 rectangles span 1620 units (1.5 x 1080): right only for a 720x480 picture. At this site
	// f10 becomes display width / 1620, which places the bar group where a 720x480 4:3 picture has it.
	inline constexpr std::uint32_t hud_x_scale_site = 0x132c70;
	inline constexpr code_digest::site<15> hud_code{
		{0x132c48, 0x132c4c, 0x132c50, 0x132c54, 0x132c58, 0x132c5c, 0x132c60, 0x132c64, 0x132c68, 0x132c6c, 0x132c70, 0x132c74,
			0x132c78, 0x132c7c, 0x46c09c},
		code_digest::parse("30e7d75588d308333341195ebadeba549d926e99c11ea7cc908f21cfb9601e55")};
	inline constexpr float standard_layout_width = 1620.0f;
	inline float hud_x_scale(std::uint32_t width) noexcept
	{
		return static_cast<float>(width) / standard_layout_width;
	}

	// The graphics library's projection load (0x3586ac) copies the game's matrix to its context + 0x70 and reaches
	// 0x358714 after the copy, with the context in r31. A 16:9 perspective matrix there gets row 1's y scale for 4:3 (x
	// scale x 4/3): the same horizontal view, more above and below. Only the library's copy changes; the library copies the
	// game's matrix again at every load.
	inline constexpr std::uint32_t projection_copied = 0x358714;
	inline constexpr std::uint32_t projection_copy = 0x70, projection_x_scale = projection_copy, projection_y_scale = projection_copy + 0x14;
	inline constexpr code_digest::site<40> projection_code{
		{0x3586ac, 0x3586b0, 0x3586b4, 0x3586b8, 0x3586bc, 0x3586c0, 0x3586c4, 0x3586c8, 0x3586cc, 0x3586d0, 0x3586d4, 0x3586d8,
			0x3586dc, 0x3586e0, 0x3586e4, 0x3586e8, 0x3586ec, 0x3586f0, 0x3586f4, 0x3586f8, 0x3586fc, 0x358700, 0x358704, 0x358708,
			0x35870c, 0x358710, 0x358714, 0x358718, 0x35871c, 0x358720, 0x358724, 0x358728, 0x35872c, 0x358730, 0x358734, 0x358738,
			0x35873c, 0x358740, 0x358744, 0x358748},
		code_digest::parse("74a51d7ae8c6bc4f67d40674971ce1dfc67d82b18115f9181f5af0486f61c180")};
	// Perspective cameras have an x scale of a few units; 2D screen matrices are far outside this range.
	inline std::optional<float> standard_y_scale(float x_scale, float y_scale) noexcept
	{
		const double x = x_scale, y = y_scale;
		if (!(x > 0.5 && x < 10.0) || !(std::abs(y / x - 16.0 / 9.0) < 0.01))
			return std::nullopt;
		return static_cast<float>(x * 4.0 / 3.0);
	}

	// The probe sites: the camera's in every run of the game, the others only in a 4:3 run.
	inline constexpr std::array<std::uint32_t, 2> camera_sites{camera_first_flag, camera_second_flag};
	inline constexpr std::array<std::uint32_t, 2> standard_sites{hud_x_scale_site, projection_copied};

	// The register a site's probe replaces, which the generated code loads again after the call.
	enum class replaced : std::uint8_t
	{
		none,
		gpr0,
		fpr10,
	};
	constexpr replaced replaced_register(std::uint32_t site) noexcept
	{
		if (site == camera_first_flag || site == camera_second_flag)
			return replaced::gpr0;
		if (site == hud_x_scale_site)
			return replaced::fpr10;
		return replaced::none;
	}
} // namespace pbd::display_shape
