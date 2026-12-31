#pragma once

#include "Emu/PBD/core/display/pbd_control_bar.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"

// Where each notice over a lobby set sits on the 1280x720 canvas, in canvas units. Text is
// placed by its line's centre; an em is the face's size.
namespace pbd::set_notices::layout
{
	inline constexpr float margin = pbd::control_bar::left, right_edge = 1280.f - margin;
	// The setup pictures at their own size: a rank plate (192 x 96 at 1080p) and the placement plate (1.28x as wide), and both
	// at Set complete's big size; the lamps at the big size.
	inline constexpr float rank_w = 132.f, rank_h = 66.f, placing_w = 169.f, placing_h = 66.f;
	inline constexpr float big_rank_w = 176.f, big_rank_h = 88.f, big_placing_w = 225.f, big_placing_h = 88.f;
	inline constexpr float big_lamps_w = 290.f, big_lamps_h = 134.f;
	// A card on a cover: the fighter caption, the name and the plate under it.
	inline constexpr float card_caption_y = 555.f, card_name_y = 581.f, card_name_em = 28.f, card_plate_top = 589.f;
	// The plate's edge: 4 outside the card's edge.
	inline constexpr float card_plate_inset = 4.f;
	// The cover's middle: the tag, the headline and the caption at the foot.
	inline constexpr float cover_tag_y = 308.f, cover_headline_y = 357.f, cover_headline_em = 58.f, cover_caption_y = 627.f;
	// The VS screen's score, in the gap between the game's two W/L bars, and its caption below them; over a cover the stake
	// word 30 above the card.
	inline constexpr float vs_score_y = 588.f, vs_score_em = 50.f, vs_caption_y = 628.f, vs_stake_top = 518.f, stake_h = 22.f;
	// Over the stock VS screen the stake word sits 6 above the game's name bar (its top at 438), at the plate's outer
	// edge, and clear of the GET READY banner (its bottom about 384).
	inline constexpr float vs_game_stake_top = 410.f;
	// The intro's pill: the 1000 x 400 pill picture drawn 1:1 at 1080p, its body 855 x 201 centred at (960, 541).
	inline constexpr float pill_x = 306.67f, pill_y = 227.33f, pill_w = 666.67f, pill_h = 266.67f;
	// The life bar's plate: the game's plate box's top-left; the right side mirrors at the box's right edge.
	inline constexpr float life_plate_left = 52.f, life_plate_right = 1228.f, life_plate_top = 115.f;
	// Between games and Set complete: the name bands where the life bars were, the plates under them, the
	// stake word under a threatened plate, the score at the top, the headline and the rows on this player's side.
	inline constexpr float band_top = 84.f, band_h = 30.f, band_w = 400.f, hud_plate_top = 110.f, hud_stake_top = 178.f, hud_stake_edge = 62.f;
	inline constexpr float hud_score_y = 69.f, hud_score_em = 52.f, hud_caption_y = 108.f;
	inline constexpr float menu_x = 76.f, headline_em = 46.f, row_w = 480.f, row_h = 52.f;
	inline constexpr float row_label_y = 17.f, row_detail_y = 39.f;
	inline constexpr float between_headline_y = 275.f, between_rows_top = 318.f;
	inline constexpr float confirm_line_y = 318.f, confirm_rows_top = 342.f;
	inline constexpr float result_headline_y = 261.f, result_line_y = 306.f, result_rows_top = 332.f;
	inline constexpr float placing_plate_x = 66.f, placing_plate_top = 296.f, placing_lamps_x = 252.f, placing_lamps_top = 267.f;
	inline constexpr float placing_caption_y = 393.f, placing_rows_top = 420.f;
	inline constexpr float rank_line_y = 247.f, rank_em = 36.f, rank_caption_y = 291.f, rank_rows_top = 318.f;
	// The prompts and the rival's status along the foot.
	inline constexpr float prompt_y = pbd::control_bar::centre;
	// The waits: the headline, the gold line with its clock, the line under it.
	inline constexpr float wait_headline_y = 332.f, wait_line_y = 378.f, wait_em = 44.f, wait_track_w = 260.f;
	inline constexpr float reconnect_headline_y = 342.f, reconnect_line_y = 388.f;
	inline constexpr float controller_headline_y = 324.f, controller_line_y = 368.f;
	// The connection line during a fight and the leave chord's line: bottom centre.
	inline constexpr float net_y = 699.f, leave_y = 690.f;
	// The way out of a wait has its own row: a game that stands still mid-fight keeps its connection line.
	inline constexpr float wait_prompt_y = 662.f;
	static_assert(wait_prompt_y + 15.f < net_y - 10.f);
	// A NEW CHALLENGER: the title picture, the challenger's card, the rows, the pill under them.
	inline constexpr float challenger_art_x = 226.5f, challenger_art_y = 150.f, challenger_art_w = 827.f, challenger_art_h = 112.f;
	inline constexpr float challenger_caption_y = 307.f, challenger_name_y = 333.f, challenger_plate_top = 343.f;
	inline constexpr float challenger_rows_x = 470.f, challenger_rows_w = 340.f, challenger_rows_top = 440.f;
	inline constexpr float challenger_pill_x = 490.f, challenger_pill_y = 500.f, challenger_pill_w = 300.f, challenger_pill_h = 120.f;

	// The game picture on the 1280 x 720 canvas, and the places the lobby notices take from the game's fight HUD in it. At
	// 16:9 the picture is the whole canvas and the places are the constants above. A 4:3 player sees the middle 960 x 720
	// (the canvas fills the 16:9 area, the picture its full height, pbd_display_shape.h), and the game lays its fight HUD
	// out for 4:3 there: shorter bars, rank plates 8/9 as wide, the rows lower. The 4:3 places were measured on the game's
	// own 720 x 480 4:3 picture, which the 4:3 HUD matches: the rank plates' outer edges at 8.9 % and 90.4 % of the picture
	// width and 6 lower, the names 8 lower, the bars at 8.4 % to 44.8 % and 54.6 % to 90.9 %.
	struct picture_layout
	{
		float left, right;
		// The life bar's plate box: the left plate's left edge, the right plate's right edge, the top of both.
		float plate_left, plate_right, plate_top;
		// Between games: the name bands where the life bars were (outer edges, width and top), the plates under them,
		// the stake words under a threatened plate (outer edges and top).
		float band_left, band_right, band_w, band_top, hud_plate_top;
		float stake_left, stake_right, stake_top;

		// The edges the cards, the prompts and the statuses keep `margin` inside.
		constexpr float margin_left() const noexcept
		{
			return left + margin;
		}
		constexpr float margin_right() const noexcept
		{
			return right - margin;
		}
		// x measured `inset` in from one side's edge of the picture; `w` is the width of what starts there.
		constexpr float from_side(bool right_side, float inset, float w = 0.f) const noexcept
		{
			return right_side ? right - inset - w : left + inset;
		}
		constexpr float width() const noexcept
		{
			return right - left;
		}
	};
	inline constexpr picture_layout wide_picture{
		.left = 0.f,
		.right = 1280.f,
		.plate_left = life_plate_left,
		.plate_right = life_plate_right,
		.plate_top = life_plate_top,
		.band_left = margin,
		.band_right = right_edge,
		.band_w = band_w,
		.band_top = band_top,
		.hud_plate_top = hud_plate_top,
		.stake_left = hud_stake_edge,
		.stake_right = 1280.f - hud_stake_edge,
		.stake_top = hud_stake_top,
	};
	inline constexpr picture_layout standard_picture{
		.left = 160.f,
		.right = 1120.f,
		.plate_left = 241.f,
		.plate_right = 1034.f,
		.plate_top = 121.f,
		.band_left = 241.f,
		.band_right = 1032.f,
		.band_w = 267.f,
		.band_top = 92.f,
		.hud_plate_top = 116.f,
		.stake_left = 250.f,
		.stake_right = 1025.f,
		.stake_top = 184.f,
	};
	// The arcade view's HUD is wider and higher up (arcade_hud, pbd_display_shape.h); each place moves with its element.
	inline constexpr picture_layout arcade_picture{
		.left = 160.f,
		.right = 1120.f,
		.plate_left = 174.f,
		.plate_right = 1110.f,
		.plate_top = 107.f,
		.band_left = 170.f,
		.band_right = 1108.f,
		.band_w = 311.f,
		.band_top = 78.f,
		.hud_plate_top = 102.f,
		.stake_left = 183.f,
		.stake_right = 1101.f,
		.stake_top = 170.f,
	};
	constexpr const picture_layout& picture(display_shape::shape shown, display_shape::view view) noexcept
	{
		if (shown == display_shape::shape::wide)
			return wide_picture;
		return view == display_shape::view::arcade ? arcade_picture : standard_picture;
	}
	// This process's picture.
	inline const picture_layout& picture() noexcept
	{
		return picture(display_shape::requested(), display_shape::requested_view());
	}
} // namespace pbd::set_notices::layout
