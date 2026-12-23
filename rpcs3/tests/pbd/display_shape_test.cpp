#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

using pbd::test::check;

namespace
{
	namespace shape = pbd::display_shape;

	struct range
	{
		std::uint32_t begin, end;
		bool holds(std::uint32_t address, std::uint32_t bytes) const noexcept
		{
			return address < end && address + bytes > begin;
		}
	};

	// Every range a peer, a spectator or a replay compares: the three combat regions, the generator's thread-local state
	// (below 0x10000000, never a data address), and the session start digest's save image and player records.
	constexpr std::array<range, 5> compared{{
		{pbd::replay_memory::actors, pbd::replay_memory::actors + pbd::replay_memory::actor_records_bytes},
		{pbd::supported_game::game_mode_address, pbd::supported_game::game_mode_address + 0xc54},
		{pbd::game_address::input_history, pbd::game_address::input_history + 0x80},
		{pbd::setup_digest::save_image, pbd::setup_digest::save_image + pbd::setup_digest::save_size},
		{pbd::setup_digest::records, pbd::setup_digest::records + 2 * pbd::setup_digest::record_stride},
	}};
} // namespace

PBD_TEST(PbdDisplayShape, ReadsOnlyTheTwoShapes)
{
	check(shape::parse(nullptr) == shape::shape::wide, "unset is the game's own 16:9");
	check(shape::parse("") == shape::shape::wide);
	check(shape::parse("16:9") == shape::shape::wide);
	check(shape::parse("4:3") == shape::shape::standard);
	for (const char* text : {"4:3 ", "43", "4/3", "16:10", "standard", "1"})
		check(!shape::parse(text), "anything else is a launch error, never a guess");
	check(shape::environment_name == "PBD_DISPLAY_SHAPE");
}

PBD_TEST(PbdDisplayShape, TheLayoutFlagFollowsTheShape)
{
	check(shape::layout_flag_value(shape::shape::wide) == 1, "1 lays 2D screens out for 16:9, as the game stores it at 16:9");
	check(shape::layout_flag_value(shape::shape::standard) == 0);
	check(shape::layout_flag_address == 0x106246e9);
}

PBD_TEST(PbdDisplayShape, HudScaleIsTheGameOwnAt720x480)
{
	// The 4:3 branch scales x by height / 1080 over a 1620-unit frame: right at 720x480, where width / 1620 is the same.
	check(shape::hud_x_scale(720) == 480.0f / 1080.0f, "a 720x480 picture keeps the game's own scale");
	check(shape::hud_x_scale(1920) == 1920.0f / 1620.0f, "1920 wide: 32/27");
}

PBD_TEST(PbdDisplayShape, OnlySixteenNinthPerspectiveCopiesChange)
{
	const auto y = shape::standard_y_scale(1.0f, 16.0f / 9.0f);
	check(y && *y == static_cast<float>(4.0 / 3.0), "y scale becomes x scale times 4/3");
	const float x = 0.9742f;
	const auto camera = shape::standard_y_scale(x, x * 16.0f / 9.0f);
	check(camera && *camera == static_cast<float>(static_cast<double>(x) * 4.0 / 3.0));
	check(!shape::standard_y_scale(*camera / (4.0f / 3.0f), *camera), "a 4:3 copy is left as it is, so a second visit changes nothing");
	check(!shape::standard_y_scale(0.0015625f, 0.0027778f), "2D screen matrices are left alone");
	check(!shape::standard_y_scale(12.0f, 12.0f * 16.0f / 9.0f), "x scales beyond a camera's range are left alone");
	check(!shape::standard_y_scale(-1.0f, -16.0f / 9.0f));
	check(!shape::standard_y_scale(1.0f, 1.0f));
}

PBD_TEST(PbdDisplayShape, SitesAndTheRegistersTheyReplace)
{
	check(shape::replaced_register(shape::camera_first_flag) == shape::replaced::gpr0);
	check(shape::replaced_register(shape::camera_second_flag) == shape::replaced::gpr0);
	check(shape::replaced_register(shape::hud_x_scale_site) == shape::replaced::fpr10);
	check(shape::replaced_register(shape::projection_copied) == shape::replaced::none, "the projection site writes the library's copy only");
	check(shape::replaced_register(pbd::supported_game::gpu_load_probe) == shape::replaced::none);
	for (const auto site : shape::camera_sites)
		check(std::find(shape::standard_sites.begin(), shape::standard_sites.end(), site) == shape::standard_sites.end());
	const auto covers = [](const auto& code, std::uint32_t site)
	{
		return std::find(code.addresses.begin(), code.addresses.end(), site) != code.addresses.end();
	};
	check(covers(shape::camera_code, shape::camera_first_flag) && covers(shape::camera_code, shape::camera_second_flag));
	check(covers(shape::camera_code, shape::camera_first_flag - 4) && covers(shape::camera_code, shape::camera_second_flag - 4),
		"each flag load is part of its checked code");
	check(covers(shape::hud_code, shape::hud_x_scale_site) && covers(shape::hud_code, shape::hud_x_scale_site - 4));
	check(covers(shape::projection_code, shape::projection_copied));
}

PBD_TEST(PbdDisplayShape, WrittenWordsAreOutsideEveryComparedRange)
{
	// The two guest words a 4:3 run writes: the display object's layout flag and the library's projection copy.
	const std::uint32_t projection_y = 0x10749a00 + shape::projection_y_scale;
	check(projection_y == 0x10749a84);
	for (const auto& compared_range : compared)
	{
		check(!compared_range.holds(shape::layout_flag_address, 1), "the layout flag is in no compared range");
		check(!compared_range.holds(projection_y, 4), "the projection copy is in no compared range");
	}
	// The copy lies in a 64 KiB region the trace hashes for diagnosis only.
	check(std::any_of(pbd::game_address::effect_candidate_regions.begin(), pbd::game_address::effect_candidate_regions.end(), [&](std::uint32_t base)
		{
			return projection_y >= base && projection_y < base + 0x10000;
		}));
}

PBD_TEST(PbdDisplayShape, SixteenNinthNoticesKeepTheirPlaces)
{
	namespace at = pbd::set_notices::layout;
	const auto& p = at::picture(shape::shape::wide);
	check(p.left == 0.f && p.right == 1280.f && p.margin_left() == at::margin && p.margin_right() == at::right_edge);
	check(p.plate_left == at::life_plate_left && p.plate_right == at::life_plate_right && p.plate_top == at::life_plate_top);
	check(p.band_left == at::margin && p.band_right == at::right_edge && p.band_w == at::band_w && p.band_top == at::band_top);
	check(p.hud_plate_top == at::hud_plate_top && p.stake_left == at::hud_stake_edge && p.stake_right == 1280.f - at::hud_stake_edge &&
		  p.stake_top == at::hud_stake_top);
	check(p.from_side(false, 76.f) == 76.f && p.from_side(true, 76.f, 480.f) == 1280.f - 76.f - 480.f);
}

PBD_TEST(PbdDisplayShape, LobbyNoticesStayInsideTheFourThreePicture)
{
	namespace at = pbd::set_notices::layout;
	const auto& p = at::picture(shape::shape::standard);
	// The canvas fills the 16:9 area; the 4:3 picture is its full height, centred.
	check(p.left == 640.f - 360.f * static_cast<float>(shape::standard_aspect) && p.right == 1280.f - p.left);
	const auto inside = [&](float left, float right)
	{
		return left >= p.left && right <= p.right;
	};
	// The fight's placement plate, the bands, plates and stake words between games, the cards and the prompts.
	check(inside(p.plate_left, p.plate_left + at::placing_w) && inside(p.plate_right - at::placing_w, p.plate_right), "the placement plates");
	check(inside(p.band_left, p.band_left + p.band_w) && inside(p.band_right - p.band_w, p.band_right), "the name bands");
	check(inside(p.stake_left, p.stake_left + 60.f) && inside(p.stake_right - 60.f, p.stake_right), "the stake words");
	check(inside(p.margin_left(), p.margin_right()) && inside(p.from_side(false, at::menu_x, at::row_w), p.from_side(true, at::menu_x, at::row_w) + at::row_w),
		"the cards, prompts and rows");
	// The score sits between the bands, as it does at 16:9.
	const float wide_gap = (at::right_edge - at::band_w) - (at::margin + at::band_w);
	check(p.band_left + p.band_w < 640.f - 100.f && p.band_right - p.band_w > 640.f + 100.f && wide_gap > 200.f);
	// Over the game's own 4:3 rank plates: their outer edges at 8.9 % and 90.4 % of the picture, the box 8/9 of the 16:9
	// box's inset outside them, and 6 lower.
	const float left_plate = p.left + 0.089f * p.width() - 6.f * 8.f / 9.f, right_plate = p.left + 0.904f * p.width() + 7.f * 8.f / 9.f;
	check(std::abs(p.plate_left - left_plate) < 2.f && std::abs(p.plate_right - right_plate) < 2.f && p.plate_top == at::life_plate_top + 6.f);
	// The name bands where the game's 4:3 life bars are (8.4 % to 44.8 % and 54.6 % to 90.9 %).
	check(std::abs(p.band_left - (p.left + 0.084f * p.width())) < 2.f && std::abs(p.band_right - (p.left + 0.909f * p.width())) < 2.f);
	check(p.band_w < (0.448f - 0.084f) * p.width());
}

PBD_TEST(PbdDisplayShape, ClipsKeepThePictureShape)
{
	const auto wide = shape::encoded_clip(shape::shape::wide), standard = shape::encoded_clip(shape::shape::standard);
	check(wide.width == 1280 && wide.height == 720, "16:9 clips are unchanged");
	check(standard.width * 3 == standard.height * 4, "a 4:3 player's clip plays 4:3 in any player");
	check(standard.height == wide.height && standard.width % 16 == 0 && standard.height % 16 == 0, "whole H.264 macroblocks");
	// The overlays of a 4:3 clip are composed on the 16:9 area around the picture, as the screen shows them.
	const auto canvas = shape::clip_canvas(shape::shape::standard, 1920);
	check(canvas.width == 2560 && canvas.buffer_left == 320, "a 16:9 area 4/3 as wide as the buffer, which sits in its middle");
	check(canvas.width - canvas.buffer_left - 1920 == canvas.buffer_left);
	// Canvas x 160..1120 (the picture's part of the 1280-wide overlay canvas) lands on the buffer's columns.
	check(canvas.width * 160 == canvas.buffer_left * 1280 && canvas.width * 1120 == (canvas.buffer_left + 1920) * 1280);
	const auto plain = shape::clip_canvas(shape::shape::wide, 1920);
	check(plain.width == 1920 && plain.buffer_left == 0, "16:9 clips compose over the buffer itself");
	const auto small = shape::clip_canvas(shape::shape::standard, 1280);
	check(small.buffer_left == 213 && small.width == 1706, "other buffer widths round to whole columns");
}
