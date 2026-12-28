#pragma once

// The Ranked and Quick Match notices' drawing kit, in the Versus overlay's voice: italic chrome headlines in the display
// face, the pictures in the folder PBD_NOTICE_ART names (the rank plates, the placement plate, the round-win lamps, the
// gold pill, the challenger title), name-plate rows with the gold rank plate as the chosen row,
// glyph prompts along the foot with no box, and the other player's status at the opposite edge with that side's dot. Nothing is
// drawn in a box. Text drawn in the display face falls back to nothing, never to another face (fonts_ready).

#include "pbd_lettering.h"
#include "pbd_overlay_canvas.h"
#include "Emu/PBD/core/display/pbd_control_bar.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"
#include "Emu/PBD/core/match/pbd_set_notices_layout.h"
#include "Emu/PBD/core/match/pbd_notice_art.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace rsx::overlays::pbd_ui::notices
{
	namespace model = pbd::set_notices;
	namespace at = pbd::set_notices::layout;
	namespace art = pbd::notice_art;
	using plate = pbd::game_overlay::plate;

	// The players' colours on the dots and the row mark (P1 and P2).
	inline const std::array<color4f, 2> side_color{rgb(0xFF3D57), rgb(0x3D8BFF)};
	inline const color4f row_ink = rgb(0xE9EEED, .86f), chosen_ink = rgb(0x1B1106), caption_ink = rgb(0xAEBDBD);

	// Whether a bundled face is in the executable's fonts folder. Checked once per face and logged when missing: the notices
	// then leave out the words in that face rather than let the font manager take a system face.
	bool bundled(std::string_view file);

	// The notices' faces, packed once. The display face is rasterised at one size and scaled to each headline; every size here
	// packs its Latin page into one glyph texture.
	struct faces
	{
		font* chrome = nullptr;  // PBD Display, em 40: the headlines, scaled
		font* name = nullptr;    // PBD Display, em 28: the names on the cards
		font* row = nullptr;     // PBD Display, em 15: the rows, the tags and the name bands
		font* row_end = nullptr; // PBD Display, em 18: a row's countdown
		font* caption = nullptr; // Barlow 600, em 12.5: the captions, upper case and tracked
		font* line = nullptr;    // Barlow 600, em 16: the one line under a headline, the statuses
		font* prompt = nullptr;  // Barlow 400, em 14.4: the prompts
		bool display = false;    // the display face is bundled
	};
	const faces& type();

	// A face's em in canvas units, and the scale that draws it at `em`.
	inline f32 em_of(const font* f)
	{
		return f ? f->get_size_px() / 1.2f : 0.f;
	}
	inline f32 scale_for(const font* f, f32 em)
	{
		return f ? em / em_of(f) : 1.f;
	}

	enum class align : u8
	{
		left,
		centre,
		right
	};

	// Text with tracking (letter spacing, in em) drawn glyph by glyph, its capitals centred on `centre`; returns its width.
	// Here and below a null `out` only measures.
	f32 tracked(layer* out, font* f, color4f ink, f32 x, f32 centre, std::u32string_view text, f32 scale, f32 tracking, align a = align::left,
		f32 slant = 0.f);

	// A caption: Barlow upper case, tracked 0.2 em, in the secondary ink with a soft shadow; returns its width.
	f32 caption(layer& out, f32 x, f32 centre, std::string_view words, align a = align::left, color4f ink = caption_ink);

	// One line of Barlow under a headline, with the soft shadow that keeps it readable over the game, upright or leaning like
	// the stock white italic (`slant`); returns its width.
	f32 line(layer& out, f32 x, f32 centre, std::string_view words, align a = align::left, color4f ink = text_1, f32 slant = 0.f);

	// The chrome headline: italic display caps in the select screen's white-to-steel (or gold) gradient, cut into bands over the
	// line, with a dark rim and a drop shadow. `em` is its size; returns its width.
	f32 chrome(layer* out, f32 x, f32 centre, std::string_view words, f32 em, bool gold = false, align a = align::left, bool upright = false);

	// A score in the chrome face, upright: the two numbers and between them a dash drawn as a short slanted bar at the
	// middle of the capitals (not the face's own dash).
	void score(layer& out, f32 centre_x, f32 centre_y, u32 left, u32 right, f32 em);

	// The notice pictures, decoded once from the bytes the session read and kept for the process (the renderer caches images by
	// address). Null when the picture is missing.
	const image_info* picture(u32 id);
	const image_info* picture(art::picture id);

	// A plate at (x, y) in a w x h slot: the game's rank plate, or the placement plate (the stone and its lettering). Without the
	// picture, the plate's words alone (a rank's are the name the launcher gave it, if any), never a box.
	void draw_plate(layer& out, const plate& shown, f32 x, f32 y, f32 w, f32 h, f32 alpha = 1.f);
	// The placement plate's lettering, baked on first use: a screen asks for it ahead of the frame that shows it.
	const lettering::baked& placing_letters(u32 done, u32 total);

	// The gold Placement Match pill in a w x h slot laid out in 1000 x 400 pill units: the picture and its lettering, or
	// the words alone in gold caps without the picture.
	void draw_pill(layer& out, f32 x, f32 y, f32 w, f32 h);
	// The pill's lettering, baked on first use as above.
	const lettering::baked& pill_letters();

	// The stake words (a promotion chance, a demotion risk). `edge` is their left or right end, `top` the image's top.
	void draw_stake(layer& out, model::stake_word word, f32 edge, f32 top, bool right_aligned);

	// The wide soft shades: images of one row (or column) of alpha stops, stretched where they are drawn.
	struct shades
	{
		raw_rgba left{256, 1}, left_deep{256, 1}, top{1, 128}, bottom{1, 128}, row{256, 1}, row_mid{256, 1}, band{256, 1};
		static const shades& get();

	private:
		shades();
	};

	// The game held behind a menu: a light shade, the top and foot darkened, and the menu's side darkened toward it, across
	// the game picture.
	void held_frame(layer& out, f32 shade, int menu_side, bool deep = false);

	// A menu row as the game's dark name plate; the chosen row is the gold rank plate leaning like the game's, with the player's
	// mark beside it. Secondary words and the automatic-choice countdown sit below the option on their own line.
	struct row_view
	{
		std::string label, end;
		bool enabled = true, focus = false, chosen = false, end_is_count = false;
	};
	void plate_row(layer& out, const atlas_ref& atlas, const row_view& row, f32 x, f32 top, f32 w, align side, u32 player, bool last);

	// A panel's rows as plates from `top`, the accept clock on its row until the player chose that row and it says so
	// (ACCEPTED, YOUR CHOICE); returns the bottom of the last.
	f32 choice_rows(layer& out, const atlas_ref& atlas, const pbd::game_overlay::snapshot& panel, f32 x, f32 top, f32 w, align side, u32 player);

	// Prompts at the foot on one side: glyph and Barlow with no box.
	void prompts(layer& out, const atlas_ref& atlas, const std::vector<pbd::control_bar::prompt>& items, bool right);

	// A player's status with that player's dot before it, aligned at x.
	void status_dot_at(layer& out, u32 player, std::string_view words, f32 x, f32 centre, align a);

	// A connection: 0..4 bars (green, amber or red) and the words beside them, in `fallback` when an older installation lacks
	// the notice fonts; returns its width.
	f32 net_line(layer* out, u32 bars, std::string_view words, f32 x, f32 centre, align a, font* fallback = nullptr);

	// A card on the cover, the VS screen or a challenger: the fighter's caption, the name and the plate, at a side's edge
	// (left or right aligned) or centred on x.
	struct card_view
	{
		std::string character, name;
		plate shown;
	};
	void card(layer& out, const card_view& view, f32 x, align a, f32 caption_y, f32 name_y, f32 plate_top);
} // namespace rsx::overlays::pbd_ui::notices
