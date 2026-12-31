#pragma once

// A 4:3 picture whose game logic stays byte-identical to a 16:9 player's. The game keeps every value its logic reads at
// 16:9 (the screen words, the camera aspect, the display size); only presentation changes:
// - the 2D layout flag, which only layout code reads once the camera setup is handed 16:9;
// - the x scale of the HUD bar group, which is built on the stack and passed to the graphics library;
// - the arcade view's places in the table the fight HUD is laid out from;
// - the graphics library's own copies of the fight's view and projection matrices, never the game's;
// - the presenter, which shows the 1920x1080 picture in a 4:3 rectangle.
// See docs/design/display-shape.md.

#include "Emu/PBD/core/game/pbd_code_digest.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <string_view>

namespace pbd::display_shape
{
	// Publish the loaded image and its code verdict together. Both answers expire at the next boot.
	struct code_check
	{
		std::atomic<std::uint64_t> verdict{0};

		bool matches(std::uint64_t generation, auto read) noexcept
		{
			const auto image = generation << 2;
			const auto saved = verdict.load(std::memory_order_acquire);
			if ((saved & 3) && (saved & ~std::uint64_t{3}) == image)
				return (saved & 3) == 1;
			const bool valid = read();
			verdict.store(image | (valid ? 1 : 2), std::memory_order_release);
			return valid;
		}
	};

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

	enum class view : std::uint8_t
	{
		ps3,    // What a PS3 shows on a 4:3 television
		arcade, // What the arcade cabinet shows
	};

	// PBD_DISPLAY_VIEW: which picture a 4:3 player gets; a 16:9 one does not read it. Unset or empty is the PS3's.
	inline constexpr std::string_view view_environment_name = "PBD_DISPLAY_VIEW";
	constexpr std::optional<view> parse_view(const char* text) noexcept
	{
		if (!text || !*text)
			return view::ps3;
		if (std::string_view(text) == "arcade")
			return view::arcade;
		return std::nullopt;
	}
	// This process's view; an unreadable value is a launch error, as the shape's is.
	inline view requested_view() noexcept
	{
		static const view value = parse_view(pbd::configuration::current().find(view_environment_name)).value_or(view::ps3);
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

	// The fight HUD's places: rows of x, y and the scale either way, two rows for each element, the even one for the 4:3
	// layout, in units of 1/1620 of the picture's width and 1/1080 of its height. A negative x scale mirrors the element.
	inline constexpr std::uint32_t hud_places = 0x1006a660, hud_place_bytes = 16, hud_place_rows = 300;
	inline constexpr code_digest::site<11> hud_places_code{
		{0x133bcc, 0x133bd0, 0x133bdc, 0x133be4, 0x133be8, 0x133bec, 0x133bf0, 0x133bf8, 0x133c00, 0x133c04, 0x46c0a4},
		code_digest::parse("381b4a7a3bf488445cea6fa77f9940cfe55159d88d950fa162da81210237157b")};
	// Rows `first` to `last`, `step` apart, all at one place.
	struct hud_group
	{
		std::uint32_t first, last, step;
		std::array<float, 4> place;
	};

	// What sets one 4:3 view apart from another.
	struct standard_view
	{
		float nearest;                  // The fight camera comes this near to the point it looks at.
		float widening;                 // How much wider than the shot asks its lens is; the 16:9 camera has wide_widening.
		std::span<const hud_group> hud; // The HUD's places that differ from the game's own 4:3 ones.
	};
	inline constexpr float wide_widening = 1.07f;
	// A PS3 set to a 4:3 television: the two values the game stores for a 4:3 screen, which make the fight's 50 degrees 53.57.
	inline constexpr standard_view ps3_view{4200.0f, 15.0f / 14.0f, {}};
	// The arcade cabinet: the PS3's 4:3 camera with a lens that is not widened, and a larger HUD nearer the picture's edges.
	inline constexpr std::array<hud_group, 28> arcade_hud{{
		// The life bars' frames.
		{180, 180, 2, {-0.4f, 46.4f, 0.868f, 1.15f}},
		{182, 182, 2, {1619.9f, 46.2f, -0.868f, 1.15f}},
		// Their damage and health.
		{184, 188, 4, {686.0f, 48.8f, -0.863f, 1.09f}},
		{186, 190, 4, {935.8f, 48.6f, 0.8605f, 1.09f}},
		// The timer's tens and units.
		{224, 242, 2, {674.8f, 33.9f, 1.203f, 1.052f}},
		{244, 262, 2, {769.1f, 33.9f, 1.203f, 1.052f}},
		// The round lamps' housings.
		{76, 92, 4, {423.4f, 102.7f, 1.036f, 0.9f}},
		{78, 94, 4, {1197.9f, 102.7f, -1.036f, 0.9f}},
		// The lamps of rounds won.
		{96, 96, 2, {529.4f, 18.2f, 1.036f, 0.9f}},
		{98, 98, 2, {814.9f, 18.2f, 1.036f, 0.9f}},
		{100, 100, 2, {486.3f, 18.2f, 1.036f, 0.9f}},
		{102, 102, 2, {856.0f, 18.2f, 1.036f, 0.9f}},
		{104, 104, 2, {445.0f, 18.2f, 1.036f, 0.9f}},
		{106, 106, 2, {897.3f, 18.2f, 1.036f, 0.9f}},
		{108, 108, 2, {407.4f, 18.2f, 1.036f, 0.9f}},
		{110, 110, 2, {937.6f, 18.2f, 1.036f, 0.9f}},
		{112, 112, 2, {365.8f, 18.2f, 1.036f, 0.9f}},
		{114, 114, 2, {978.9f, 18.2f, 1.036f, 0.9f}},
		// The fighters' names.
		{6, 6, 2, {39.0f, 121.6f, 1.085f, 1.17f}},
		{8, 8, 2, {1297.5f, 121.6f, 1.085f, 1.17f}},
		// The lightning behind them.
		{10, 10, 2, {-34.0f, 112.0f, 1.0f, 0.82f}},
		{12, 12, 2, {1352.0f, 112.0f, 1.0f, 0.82f}},
		// The players' names.
		{14, 14, 2, {-50.0f, 111.0f, 1.0f, 1.0f}},
		{16, 16, 2, {1739.0f, 111.0f, -1.0f, 1.0f}},
		// The rank plates.
		{26, 26, 2, {26.4f, 158.5f, 1.0f, 1.0f}},
		{28, 28, 2, {1597.0f, 158.5f, 1.0f, 1.0f}},
		// The CHAMPION and CHALLENGER labels.
		{276, 276, 2, {201.0f, 13.0f, 1.0f, 1.0f}},
		{278, 278, 2, {1716.0f, 13.0f, 1.0f, 1.0f}},
	}};
	inline constexpr standard_view arcade_view{4200.0f, 1.0f, arcade_hud};
	constexpr const standard_view& values_of(view v) noexcept
	{
		return v == view::arcade ? arcade_view : ps3_view;
	}

	// The graphics library's projection load (0x3586ac) copies the game's matrix to its context + 0x70 and reaches
	// 0x358714 after the copy, with the context in r31. A 16:9 perspective matrix there gets a y scale of 4/3 of its x scale,
	// and the camera's own lens gets the view's widening. Only the library's copy changes; the library copies the game's matrix
	// again at every load.
	inline constexpr std::uint32_t projection_copied = 0x358714;
	inline constexpr std::uint32_t projection_copy = 0x70, projection_x_scale = projection_copy, projection_y_scale = projection_copy + 0x14;
	// The camera's lens is its shot's angle in degrees times its widening (0x81420): 1.07 in a fight, more in an intro, 1 for a
	// shot that is not widened. Other passes, the light's among them, load a plain lens of 50 degrees, alike in both shapes.
	inline constexpr std::uint32_t camera_angle = 0x10099854, camera_widening = 0x100537d0;
	inline constexpr code_digest::site<49> projection_code{
		{0x3586ac, 0x3586b0, 0x3586b4, 0x3586b8, 0x3586bc, 0x3586c0, 0x3586c4, 0x3586c8, 0x3586cc, 0x3586d0, 0x3586d4, 0x3586d8,
			0x3586dc, 0x3586e0, 0x3586e4, 0x3586e8, 0x3586ec, 0x3586f0, 0x3586f4, 0x3586f8, 0x3586fc, 0x358700, 0x358704, 0x358708,
			0x35870c, 0x358710, 0x358714, 0x358718, 0x35871c, 0x358720, 0x358724, 0x358728, 0x35872c, 0x358730, 0x358734, 0x358738,
			0x35873c, 0x358740, 0x358744, 0x358748, 0x81424, 0x81428, 0x8145c, 0x81460, 0x81464, 0x81468, 0x8146c, 0x46984c,
			0x469894},
		code_digest::parse("50991a9382082ff3a25dbed45e1f8f97db012e8d8bbe9e7b023bbcabf1764b06")};
	struct projection_scales
	{
		float x, y;
	};
	struct camera_lens
	{
		float angle, widening;
	};
	// The x scale of a lens that many degrees wide, with the game's rounding: whole parts of a 65536th turn, halved.
	inline double lens_scale(double degrees) noexcept
	{
		return 1 / std::tan(std::floor(std::floor(degrees * 65536 / 360 + 0.5) / 2) * std::numbers::pi / 32768);
	}
	// Perspective cameras have an x scale of a few units; 2D screen matrices are far outside this range.
	inline std::optional<projection_scales> standard_scales(const standard_view& view, const camera_lens& camera, float x_scale, float y_scale) noexcept
	{
		const double x = x_scale, y = y_scale;
		if (!(x > 0.5 && x < 10.0) || !(std::abs(y / x - 16.0 / 9.0) < 0.01))
			return std::nullopt;
		const double angle = double{camera.angle} * camera.widening;
		const bool widened = camera.widening > 1 && std::abs(x / lens_scale(angle) - 1) < 0.001;
		const float lens = widened ? static_cast<float>(lens_scale(angle * view.widening / wide_widening)) : x_scale;
		return projection_scales{lens, static_cast<float>(lens * 4.0 / 3.0)};
	}

	// 0x814e4 loads the fight's view into the graphics library: 0x35c9a0 builds it from the camera's eye (r29) and the point
	// it looks at (r28) and copies it to the context + 0x20. At 0x81568, after the copy, the view takes the 4:3 camera's
	// place, which is nearer on the same line: only the depth it adds to every point changes. The models' matrices, the
	// culling planes, the fog and the effects all follow from this copy.
	inline constexpr std::uint32_t view_loaded = 0x81568;
	inline constexpr std::uint32_t library_context = 0x10749a00, view_copy = library_context + 0x20;
	inline constexpr std::uint32_t view_depth = view_copy + 0x38; // The fourth of the depth row's words, 0x10 apart.
	// The first of the two eyes 0x814e4 can load, and the point it looks at.
	inline constexpr std::uint32_t fight_eye = 0x100998d8, fight_look = 0x100998f0;
	inline constexpr code_digest::site<21> view_code{
		{0x814e8, 0x814f8, 0x81504, 0x81544, 0x81548, 0x8154c, 0x81550, 0x81554, 0x81558, 0x8155c, 0x81560, 0x81564, 0x81568,
			0x8156c, 0x81570, 0x81574, 0x35c9f0, 0x35c9f4, 0x35c9f8, 0x46984c, 0x4702f0},
		code_digest::parse("7a06e892dd436bdb6417c03efc37957b516967f934d309330bca81e8caf557fb")};

	// The camera's words, only read: the two fighters' places, its least distance (5000 in a 16:9 fight, 5400 for some
	// pairs), the frames it still counts after a cut, from 5 down, and the kind of shot.
	inline constexpr std::uint32_t camera_left_fighter = 0x10099b70, camera_right_fighter = 0x10099b80;
	inline constexpr std::uint32_t camera_least_distance = 0x100537f8, camera_cut_frames = 0x10099b50, camera_shot = 0x10099e30;
	using point = std::array<float, 3>;
	// Shots whose distance follows the fighters: the fight, its close-ups and the way in at a round's start. The others
	// (intros, knock-outs, win poses) stand where the game places them.
	constexpr bool follows_fighters(std::uint32_t shot) noexcept
	{
		return shot == 0 || shot == 3 || shot == 4 || shot == 7;
	}
	struct fight_camera
	{
		point eye, look, left, right;
		float least_distance;
		std::uint32_t cut_frames, shot, frame;

		double distance() const noexcept
		{
			return std::hypot(double{look[0]} - eye[0], double{look[1]} - eye[1], double{look[2]} - eye[2]);
		}
	};

	// How much nearer the 4:3 camera comes to these fighters once it has settled. The game wants a distance of 1120 + 25/27 of
	// the width the fighters take with 500 units added on either side, or 2.5 times their difference in height (0x873fc),
	// and never goes below the least one.
	inline double settled_step(const standard_view& view, const fight_camera& camera) noexcept
	{
		const double x = double{camera.look[0]} - camera.eye[0], z = double{camera.look[2]} - camera.eye[2];
		const double apart_x = double{camera.left[0]} - camera.right[0], apart_z = double{camera.left[2]} - camera.right[2];
		const double level = std::hypot(x, z), apart = std::hypot(apart_x, apart_z);
		if (!(level > 0 && apart > 0))
			return 0;
		const double width = std::abs(apart_x * z - apart_z * x) / level * (1 + 1000 / apart);
		const double height = std::abs(double{camera.left[1]} - camera.right[1]);
		const double wanted = std::max({width * 25 / 27 + 1120, height * 2.5, double{view.nearest}});
		return std::max(camera.least_distance - wanted, 0.0);
	}

	// The 4:3 camera's lead over the 16:9 one, in the game's own steps: a tenth of the way to the settled one each frame, and
	// from a cut's far start in the same share of the way as the 16:9 camera has come. It is counted in the game's
	// frames, so frames simulated again after a rollback leave it as it is.
	class camera_step
	{
	public:
		double at(const standard_view& view, const fight_camera& camera) noexcept
		{
			const double distance = camera.distance();
			const std::int64_t passed = std::int64_t{camera.frame} - m_frame;
			const bool another_fight = !m_started || std::abs(passed) > longest_gap;
			if (passed > 0 || another_fight)
			{
				const double settled = settled_step(view, camera), least = camera.least_distance;
				const bool coming_in = distance > least + 1;
				if (!follows_fighters(camera.shot))
				{
					m_start = m_step = 0;
				}
				else if (another_fight || camera.cut_frames > m_cut_frames || (camera.cut_frames && distance > m_start))
				{
					m_start = coming_in ? distance : 0;
					m_step = another_fight && !coming_in ? settled : 0;
				}
				else if (coming_in && m_start > least)
				{
					m_step = settled * std::max(m_start - distance, 0.0) / (m_start - least);
				}
				else
				{
					m_start = 0;
					m_step = settled + (m_step - settled) * std::pow(0.9, static_cast<double>(passed));
				}
				m_started = true;
				m_frame = camera.frame;
				m_cut_frames = camera.cut_frames;
			}
			if (!follows_fighters(camera.shot))
				return 0;
			const double step = std::min(m_step, std::max(distance - view.nearest, 0.0));
			return std::isfinite(step) ? step : 0;
		}

	private:
		static constexpr std::int64_t longest_gap = 30;
		bool m_started = false;
		std::uint32_t m_frame = 0, m_cut_frames = 0;
		double m_start = 0, m_step = 0; // Where the camera started after a cut, or 0 once it has come in.
	};

	// The depth word of a view copy moved `step` nearer, if the copy still shows the point looked at from the game's own
	// distance. `depth_row` is the row of the copy that gives a point's depth, its last word included.
	inline std::optional<float> nearer_depth(const std::array<float, 4>& depth_row, const fight_camera& camera, double step) noexcept
	{
		const double look =
			double{depth_row[0]} * camera.look[0] + double{depth_row[1]} * camera.look[1] + double{depth_row[2]} * camera.look[2] + depth_row[3];
		if (!(step > 0) || !(std::abs(look + camera.distance()) < std::min(step, 1.0)))
			return std::nullopt;
		return static_cast<float>(depth_row[3] + step);
	}

	// The probe sites: the camera's in every run of the game, the others only in a 4:3 run.
	inline constexpr std::array<std::uint32_t, 2> camera_sites{camera_first_flag, camera_second_flag};
	inline constexpr std::array<std::uint32_t, 3> standard_sites{hud_x_scale_site, view_loaded, projection_copied};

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
