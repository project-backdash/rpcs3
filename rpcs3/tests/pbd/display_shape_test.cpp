#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"
#include "Emu/PBD/core/match/pbd_set_notices_layout.h"

#include "Emu/RSX/Overlays/overlay_frame.h"

#include <algorithm>
#include <array>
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

PBD_TEST(PbdDisplayShape, ReadsOnlyTheTwoViews)
{
	check(shape::parse_view(nullptr) == shape::view::ps3 && shape::parse_view("") == shape::view::ps3, "unset is a PS3's 4:3 picture");
	check(shape::parse_view("arcade") == shape::view::arcade);
	for (const char* text : {"Arcade", "arcade ", "ps3", "4:3", "1"})
		check(!shape::parse_view(text), "anything else is a launch error");
	check(shape::view_environment_name == "PBD_DISPLAY_VIEW");
	check(&shape::values_of(shape::view::ps3) == &shape::ps3_view && &shape::values_of(shape::view::arcade) == &shape::arcade_view);
}

PBD_TEST(PbdDisplayShape, TheLayoutFlagFollowsTheShape)
{
	check(shape::layout_flag_value(shape::shape::wide) == 1, "1 lays 2D screens out for 16:9, as the game stores it at 16:9");
	check(shape::layout_flag_value(shape::shape::standard) == 0);
}

PBD_TEST(PbdDisplayShape, HudScaleIsTheGameOwnAt720x480)
{
	// The 4:3 branch scales x by height / 1080 over a 1620-unit frame: right at 720x480, where width / 1620 is the same.
	check(shape::hud_x_scale(720) == 480.0f / 1080.0f, "a 720x480 picture keeps the game's own scale");
	check(shape::hud_x_scale(1920) == 1920.0f / 1620.0f, "1920 wide: 32/27");
}

PBD_TEST(PbdDisplayShape, OnlySixteenNinthPerspectiveCopiesChange)
{
	const auto scales = [](float x, float y, shape::camera_lens camera = {50.0f, 1.07f})
	{
		return shape::standard_scales(shape::ps3_view, camera, x, y);
	};
	const auto wide = [&](float x, shape::camera_lens camera = {50.0f, 1.07f})
	{
		const auto copy = scales(x, x * 16.0f / 9.0f, camera);
		check(copy && copy->y == static_cast<float>(copy->x * 4.0 / 3.0), "the y scale is 4/3 of the x scale");
		check(!scales(copy->x, copy->y, camera), "a 4:3 copy is left as it is, so a second visit changes nothing");
		return copy->x;
	};
	check(std::abs(wide(1.98429f) - 1.98098f) < 1e-5f, "the fight's lens gets the x scale a PS3 has at 4:3");
	check(std::abs(wide(1.4312f, {54.43f, 1.284f}) - 1.4286f) < 1e-4f, "and so does an intro's wider one");
	check(wide(2.144567f) == 2.144567f, "a plain lens of 50 degrees is alike in both shapes, in a fight");
	check(wide(2.144567f, {50.0f, 1.0f}) == 2.144567f, "and as the camera's own");

	// The arcade's lens is the shot's own angle, so a fight has the plain lens there.
	const auto arcade = [](float x, shape::camera_lens camera)
	{
		return shape::standard_scales(shape::arcade_view, camera, x, x * 16.0f / 9.0f)->x;
	};
	check(std::abs(arcade(1.98429f, {50.0f, 1.07f}) - 2.144567f) < 1e-5f, "the arcade's fight lens");
	check(arcade(2.144567f, {50.0f, 1.07f}) == 2.144567f, "the plain lens stays");
	check(!scales(0.0015625f, 0.0027778f), "2D screen matrices are left alone");
	check(!scales(12.0f, 12.0f * 16.0f / 9.0f), "x scales beyond a camera's range are left alone");
	check(!scales(-1.0f, -16.0f / 9.0f));
	check(!scales(1.0f, 1.0f));
}

namespace
{
	// A level camera `distance` in front of two fighters side by side.
	shape::fight_camera facing(float distance, float apart, std::uint32_t frame = 0, std::uint32_t cut_frames = 0, float least = 5000.0f)
	{
		return {{0, 1127, -distance}, {0, 1127, 0}, {apart / 2, 1000, 0}, {-apart / 2, 1000, 0}, least, cut_frames, 0, frame};
	}
	bool equal(double value, double wanted)
	{
		return std::abs(value - wanted) < 1e-3;
	}
} // namespace

PBD_TEST(PbdDisplayShape, ThePs3CameraStandsWhereThe43GamePutsIt)
{
	const auto settled = [](const shape::fight_camera& camera)
	{
		return shape::settled_step(shape::ps3_view, camera);
	};
	check(equal(settled(facing(5000, 2000)), 800), "at a round's start places the 4:3 camera stands at 4200, the 16:9 camera at 5000");
	check(equal(settled(facing(5400, 2000, 0, 0, 5400)), 1200), "and the same 4200 for the pairs whose 16:9 camera stops at 5400");
	check(equal(settled(facing(5000, 2600)), 5000 - (3600.0 * 25 / 27 + 1120)), "fighters 2600 apart need more than 4200");
	check(settled(facing(5750, 4000)) == 0, "far apart, both cameras stand where the fighters fit");
	auto thrown = facing(5000, 2000);
	thrown.left[1] += 1800;
	check(equal(settled(thrown), 500), "a fighter thrown high needs 2.5 times the difference in height");
	auto behind = facing(5000, 0);
	behind.left[2] = 3000;
	check(equal(settled(behind), 800), "fighters behind each other take only the 500 units on either side");
	check(settled({}) == 0, "a camera not set up yet changes nothing");
}

PBD_TEST(PbdDisplayShape, TheStepGlidesWithTheGamesFrames)
{
	shape::camera_step step;
	const auto at = [&](const shape::fight_camera& camera)
	{
		return step.at(shape::ps3_view, camera);
	};
	check(equal(at(facing(5000, 2000, 100)), 800), "a fight joined under way starts where its camera has settled");
	const auto wide = [&](std::uint32_t frame)
	{
		return at(facing(5000, 3200, frame));
	};
	check(equal(wide(101), 720) && equal(wide(101), 720), "a tenth of the way each frame, once for all of a frame's visits");
	check(equal(wide(99), 720) && equal(wide(100), 720) && equal(wide(101), 720), "frames simulated again leave it as it is");
	check(equal(wide(102), 648) && equal(wide(104), 648 * 0.81), "frames not drawn count too");
	check(wide(134) < 800 * 0.05, "a wrong step heals within 30 frames");
	// A cut to the round's far start, and the way in from there.
	check(at(facing(10000, 2000, 135, 5)) == 0, "a cut shows both cameras in one place");
	check(equal(at(facing(7500, 2000, 136, 4)), 400) && equal(at(facing(5500, 2000, 140)), 720), "half the way in, half the step");
	check(at(facing(5000, 2000, 141)) > 720, "and it settles from there");
	// Near cameras stand alike in both, whatever the fighters' places ask for.
	check(at(facing(2000, 2000, 142, 5)) == 0 && at(facing(2000, 2000, 170)) == 0);
	check(at(facing(4000, 2000, 171, 5)) == 0 && at(facing(4200, 2000, 172, 4)) == 0);
	check(equal(at(facing(5000, 2000, 20000)), 800), "another fight starts afresh");
	auto knock_out = facing(4900, 2000, 20001);
	knock_out.shot = 6;
	for (auto frame : {19999u, 20000u})
	{
		knock_out.frame = frame;
		check(at(knock_out) == 0);
		check(equal(at(facing(5000, 2000, 20000)), 800));
	}
	knock_out.frame = 20001;
	check(at(knock_out) == 0, "a shot placed by the game stands alike in both");
}

PBD_TEST(PbdDisplayShape, TheViewCopyMovesOnceAlongItsOwnAxis)
{
	const auto camera = facing(5000, 2000);
	// The depth row of a view from (0, 1127, -5000) along +z.
	const std::array<float, 4> row{0, 0, -1, -5000};
	const auto moved = shape::nearer_depth(row, camera, 800);
	check(moved && *moved == -4200.0f, "the point looked at is 800 nearer");
	check(!shape::nearer_depth({0, 0, -1, *moved}, camera, 800), "a second visit changes nothing");
	check(!shape::nearer_depth(row, camera, 0));
	check(!shape::nearer_depth({0, 0, -1, -4990}, camera, 800), "a view of another camera is left alone");
}

PBD_TEST(PbdDisplayShape, TheArcadeHudMovesOnlyRowsOfTheFourThreeLayout)
{
	check(shape::ps3_view.hud.empty(), "a PS3's 4:3 HUD is the game's own");
	check(shape::arcade_view.nearest == shape::ps3_view.nearest, "both views have one camera");
	std::array<bool, shape::hud_place_rows> placed{};
	for (const auto& group : shape::arcade_hud)
	{
		check(group.step && group.last >= group.first && (group.last - group.first) % group.step == 0);
		for (std::uint32_t row = group.first; row <= group.last; row += group.step)
		{
			check(row < shape::hud_place_rows && row % 2 == 0, "the odd rows are the 16:9 layout's");
			check(!placed[row], "one place for each element");
			placed[row] = true;
		}
	}
}

PBD_TEST(PbdDisplayShape, SitesAndTheRegistersTheyReplace)
{
	check(shape::replaced_register(shape::camera_first_flag) == shape::replaced::gpr0);
	check(shape::replaced_register(shape::camera_second_flag) == shape::replaced::gpr0);
	check(shape::replaced_register(shape::hud_x_scale_site) == shape::replaced::fpr10);
	check(shape::replaced_register(shape::view_loaded) == shape::replaced::none && shape::replaced_register(shape::projection_copied) == shape::replaced::none,
		"the matrix sites write the library's copies only");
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
	check(covers(shape::view_code, shape::view_loaded) && covers(shape::view_code, shape::view_loaded - 4), "the call that loads the view is checked");
	check(covers(shape::projection_code, shape::projection_copied));
}

PBD_TEST(PbdDisplayShape, WrittenWordsAreOutsideEveryComparedRange)
{
	// The guest words a 4:3 run writes: the display object's layout flag, two in the library's projection copy, one in its
	// view copy and, for the arcade view, rows of the HUD's places.
	const std::uint32_t layout_flag = 0x10624680 + shape::layout_flag;
	const std::uint32_t projection_x = shape::library_context + shape::projection_x_scale, projection_y = shape::library_context + shape::projection_y_scale;
	check(projection_x == 0x10749a70 && projection_y == 0x10749a84 && shape::view_depth == 0x10749a58);
	for (const auto& compared_range : compared)
	{
		check(!compared_range.holds(layout_flag, 1), "the layout flag is in no compared range");
		check(!compared_range.holds(projection_x, 4) && !compared_range.holds(projection_y, 4), "the projection copy is in no compared range");
		check(!compared_range.holds(shape::view_depth, 4), "the view copy is in no compared range");
		check(!compared_range.holds(shape::hud_places, shape::hud_place_rows * shape::hud_place_bytes), "the HUD's places are in no compared range");
	}
	// The copies lie in a 64 KiB region the trace hashes for diagnosis only.
	check(std::any_of(pbd::game_address::effect_candidate_regions.begin(), pbd::game_address::effect_candidate_regions.end(), [&](std::uint32_t base)
		{
			return shape::view_depth >= base && projection_y < base + 0x10000;
		}));
}

PBD_TEST(PbdDisplayShape, SixteenNinthNoticesKeepTheirPlaces)
{
	namespace at = pbd::set_notices::layout;
	const auto& p = at::picture(shape::shape::wide, shape::view::ps3);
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
	for (const auto view : {shape::view::ps3, shape::view::arcade})
	{
		const auto& p = at::picture(shape::shape::standard, view);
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
		check(inside(p.margin_left(), p.margin_right()) &&
				  inside(p.from_side(false, at::menu_x, at::row_w), p.from_side(true, at::menu_x, at::row_w) + at::row_w),
			"the cards, prompts and rows");
		// The score sits between the bands, as it does at 16:9.
		const float wide_gap = (at::right_edge - at::band_w) - (at::margin + at::band_w);
		check(p.band_left + p.band_w < 640.f - 100.f && p.band_right - p.band_w > 640.f + 100.f && wide_gap > 200.f);
	}
	const auto& p = at::picture(shape::shape::standard, shape::view::ps3);
	// Over the game's own 4:3 rank plates: their outer edges at 8.9 % and 90.4 % of the picture, the box 8/9 of the 16:9
	// box's inset outside them, and 6 lower.
	const float left_plate = p.left + 0.089f * p.width() - 6.f * 8.f / 9.f, right_plate = p.left + 0.904f * p.width() + 7.f * 8.f / 9.f;
	check(std::abs(p.plate_left - left_plate) < 2.f && std::abs(p.plate_right - right_plate) < 2.f && p.plate_top == at::life_plate_top + 6.f);
	// The name bands where the game's 4:3 life bars are (8.4 % to 44.8 % and 54.6 % to 90.9 %).
	check(std::abs(p.band_left - (p.left + 0.084f * p.width())) < 2.f && std::abs(p.band_right - (p.left + 0.909f * p.width())) < 2.f);
	check(p.band_w < (0.448f - 0.084f) * p.width());
	// The arcade's rank plates stand as far from the game's own 4:3 ones (140, 1468, 180) as the notices over them do.
	const auto place = [](std::uint32_t row)
	{
		return std::find_if(shape::arcade_hud.begin(), shape::arcade_hud.end(), [&](const auto& group)
			{
				return group.first == row;
			})
		    ->place;
	};
	const auto& arcade = at::picture(shape::shape::standard, shape::view::arcade);
	const float across = arcade.width() / 1620.f, down = 720.f / 1080.f;
	check(std::abs(arcade.plate_left - p.plate_left - (place(26)[0] - 140.f) * across) < 1.f);
	check(std::abs(arcade.plate_right - p.plate_right - (place(28)[0] - 1468.f) * across) < 1.f);
	check(std::abs(arcade.plate_top - p.plate_top - (place(26)[1] - 180.f) * down) < 1.f &&
		  arcade.hud_plate_top - p.hud_plate_top == arcade.plate_top - p.plate_top);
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

PBD_TEST(PbdDisplayShape, AGraphWithOneHundredFramesUsesOnlyTheWorstForOnePercent)
{
	using rsx::overlays::one_percent_count;
	check(one_percent_count(0) == 0 && one_percent_count(1) == 1);
	check(one_percent_count(99) == 1 && one_percent_count(100) == 1);
	check(one_percent_count(101) == 2 && one_percent_count(200) == 2);
}

PBD_TEST(PbdDisplayShape, ARecordedFlipAdvancesTheOverlayOnce)
{
	struct counter
	{
		int frames = 0;
		void update(int)
		{
			++frames;
		}
	} view;
	int ticks = 0;
	const auto clock = [&]
	{
		return ++ticks;
	};
	rsx::overlays::finish_pass(view, true, clock);
	check(view.frames == 0);
	rsx::overlays::finish_pass(view, false, clock);
	check(view.frames == 1 && ticks == 1);
}

PBD_TEST(PbdDisplayShape, RoundedBackgroundsUseTheSameVerticalAxisAsThePass)
{
	struct area
	{
		int y1, y2;
		area flipped_vertical() const
		{
			return {y2, y1};
		}
	};
	const auto capture = rsx::overlays::gl_sdf_viewport(area{15, 735}, true);
	const auto screen = rsx::overlays::gl_sdf_viewport(area{15, 735}, false);
	check(capture.y1 == 15 && capture.y2 == 735);
	check(screen.y1 == 735 && screen.y2 == 15);
}

PBD_TEST(PbdDisplayShape, CodeVerdictsExpireWithTheImageInBothDirections)
{
	pbd::display_shape::code_check site;
	unsigned reads = 0;
	for (unsigned generation = 0; generation < 3; ++generation)
	{
		const bool expected = generation != 1;
		for (unsigned visit = 0; visit < 2; ++visit)
			pbd::test::check(site.matches(generation, [&] { ++reads; return expected; }) == expected);
		pbd::test::check(reads == generation + 1);
	}
}
