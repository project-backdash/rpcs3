#include "pbd_test.h"
#include "pbd_test_directory.h"
#include "release_on_exit.h"

#include "stdafx.h"
#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/RSX/Common/ring_buffer_helper.h"
#include "Emu/RSX/Overlays/overlay_controls.h"
#include "Emu/RSX/Overlays/overlay_fonts.h"
#include "Emu/RSX/Overlays/pbd/pbd_overlay_canvas.h"
#include "Emu/RSX/Overlays/pbd/pbd_costume_drawing.h"
#include <fstream>

#include <algorithm>
#include <atomic>
#include <future>
#include <set>
#include <string>
#include <thread>
#include <vector>

using pbd::test::check;
using rsx::overlays::codepage;
using rsx::overlays::font;
using rsx::overlays::glyph_cells;

namespace
{
	// Characters the test fonts have no glyph for.
	constexpr bool is_missing(char32_t c)
	{
		return (c >> 8) >= 0x100;
	}

	// A cell of one shade per character, which advances by its code point plus one, so a quad says which character it draws.
	glyph_cells::glyph fake_glyph(char32_t c)
	{
		glyph_cells::glyph out;
		if (is_missing(c))
			return out;
		constexpr u32 side = 48; // the cell of an 18 px font
		out.pixels.assign(side * side, static_cast<u8>(c | 1));
		out.info.x1 = out.info.y1 = side;
		out.info.xoff2 = out.info.yoff2 = 18.f;
		out.info.xadvance = static_cast<f32>(c + 1);
		return out;
	}

	// A font of 18 px built without font files.
	struct test_font final : font
	{
		mutable usz built = 0;
		mutable std::atomic<usz> batches = 0, on_this_thread = 0;
		const std::thread::id drawing_thread = std::this_thread::get_id();
		std::vector<char32_t> missing; // pages no font file covers
		std::vector<char32_t> lacking; // characters the font file of their page lacks

		test_font()
			: font("test.ttf", 13.f)
		{
		}

		std::unique_ptr<codepage> load_codepage(char32_t c) const override
		{
			const char32_t base = c & ~char32_t{0xff};
			++built;
			if (std::find(missing.begin(), missing.end(), base >> 8) != missing.end())
				return {};
			auto page = std::make_unique<codepage>();
			page->glyph_base = base;
			page->glyph_data.resize(codepage::bitmap_width * codepage::bitmap_height);
			page->pack_info.resize(codepage::char_count);
			for (u32 i = 0; i < codepage::char_count; ++i)
			{
				page->pack_info[i].xadvance = static_cast<f32>(base + i + 1);
				page->has_glyph.set(i, std::find(lacking.begin(), lacking.end(), base + i) == lacking.end());
			}
			return page;
		}

		std::vector<glyph_cells::glyph> draw_glyphs(const std::u32string& text) const override
		{
			++batches;
			if (std::this_thread::get_id() == drawing_thread)
				++on_this_thread;
			std::vector<glyph_cells::glyph> out;
			for (const char32_t c : text)
				out.push_back(fake_glyph(c));
			return out;
		}

		// The character drawn for c, or 0 while its place is kept empty.
		char32_t drawn(char32_t c)
		{
			f32 x = 0.f, y = 0.f;
			const auto quad = get_char(c, x, y);
			return quad.x1 > quad.x0 && quad.y1 == quad.y0 ? 0 : static_cast<char32_t>(x) - 1;
		}

		std::u32string drawn(std::u32string_view text)
		{
			std::u32string out;
			for (const char32_t c : text)
				out += drawn(c);
			return out;
		}

		// Frames until the characters text asked for are ready.
		void draw_waiting()
		{
			const u64 before = text_revision();
			while (text_revision() == before)
			{
				next_frame();
				std::this_thread::yield();
			}
		}

		// The bytes of this font's texture.
		u64 texture_bytes() const
		{
			const auto size = get_glyph_data_dimensions();
			check(get_glyph_data().size() == u64{size.width} * size.height * size.depth);
			return get_glyph_data().size();
		}
	};

	// Cells whose batches the test can wait for, so it counts the frames.
	struct test_cells : glyph_cells
	{
		test_cells()
			: glyph_cells(18.f)
		{
		}

		void finish_batch()
		{
			check(m_drawing.valid());
			m_drawing.wait();
		}

		bool shows(char32_t c)
		{
			f32 x = 0.f, y = 0.f;
			const auto quad = get_char(c, x, y);
			return quad && quad->y1 > quad->y0 && x == static_cast<f32>(c + 1);
		}

		// The two frames that have the wanted characters drawn and place them.
		void draw_waiting()
		{
			const auto draw_text = [](const std::u32string& text)
			{
				std::vector<glyph> out;
				for (const char32_t c : text)
					out.push_back(fake_glyph(c));
				return out;
			};
			next_frame(draw_text);
			if (m_drawing.valid())
				m_drawing.wait();
			next_frame(draw_text);
		}
	};

	// A chat line of `count` four-byte characters, each from its own 256-character block from `first` on.
	std::string blocks_line(char32_t first, usz count)
	{
		std::string out;
		for (usz i = 0; i < count; ++i)
		{
			const char32_t c = first + static_cast<char32_t>(i) * 0x100;
			out += static_cast<char>(0xf0 | (c >> 18));
			out += static_cast<char>(0x80 | ((c >> 12) & 0x3f));
			out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
			out += static_cast<char>(0x80 | (c & 0x3f));
		}
		return out;
	}

	// Grows as the renderer's upload heap does: to the next 64 KiB step, never past its limit, and reports success even when
	// the limit is still smaller than the block.
	struct capped_heap final : rsx::data_heap
	{
		usz limit;

		capped_heap(usz initial, usz limit)
			: limit(limit)
		{
			init(initial, "test heap");
		}

		bool grow(usz size) override
		{
			init(std::min(utils::align(m_size + size, 0x10000), limit), "test heap");
			return true;
		}
	};
} // namespace

PBD_TEST(PbdOverlayText, WrapMovesTheCharacterThatCrossesTheEdge)
{
	test_font f;
	const auto wrapped = [&](u16 width)
	{
		auto vertices = f.render_text(U"ああ", width, true);
		check(vertices.size() == 8);
		check(vertices[4].x() == 0.f && vertices[4].y() > vertices[0].y());
	};
	wrapped(18);
	f.draw_waiting();
	wrapped(static_cast<u16>(U'あ' + 1));
}

PBD_TEST(PbdOverlayText, EverydayJapaneseKoreanAndChineseTextIsWhole)
{
	test_font f;
	f.preload(U'A');
	const u64 texture = f.texture_bytes();
	for (const std::u32string_view line : {
			 U"\u3088\u308D\u3057\u304F\u304A\u9858\u3044\u3057\u307E\u3059\uFF01",
			 U"\u4ECA\u306E\u8D77\u304D\u653B\u3081\u5F37\u3059\u304E\u308B\u7B11",
			 U"\u660E\u65E5\u306F\u4ED5\u4E8B\u3060\u304B\u3089\u3082\u3046\u5BDD\u307E\u3059",
			 U"\uC624\uB298 \uC815\uB9D0 \uC7AC\uBBF8\uC788\uC5C8\uC5B4\uC694",
			 U"\uD55C \uD310 \uB354 \uD560\uAE4C\uC694? \u314B\u314B\u314B",
			 U"\uC2A4\uD2F0\uBE0C \uB108\uBB34 \uC5B4\uB835\uB124\uC694",
			 U"\u4F60\u4EEC\u4E00\u822C\u51E0\u70B9\u5F00\u59CB\u6253\u5462",
			 U"\u521A\u624D\u90A3\u4E2A\u8FDE\u62DB\u600E\u4E48\u51FA\u7684\uFF1F",
			 U"\u7F51\u901F\u4E0D\u9519\uFF0C\u518D\u6765\u4E00\u5C40\u5427",
			 U"gg \u2605 \u2192 \u2212 \u00E9\u0416\u03A9 \U0000266A",
		 })
	{
		// The line keeps its places until it is drawn, and never shows another character in them.
		for (const char32_t c : line)
			check(f.drawn(c) == c || f.drawn(c) == 0);
		f.draw_waiting();
		check(f.drawn(line) == line);
	}
	// Only the last line's Greek and Cyrillic letters made pages.
	check(f.texture_bytes() == texture + u64{2} * codepage::bitmap_width * codepage::bitmap_height);
	check(f.on_this_thread == 0);
}

PBD_TEST(PbdOverlayText, LinesOfNewBlocksCostNoMoreMemoryThanOneLine)
{
	// Fifteen lines of 70 four-byte characters, each from a block the font has not seen, as one lobby member can send.
	test_font f;
	f.preload(U'A');
	const u64 texture = f.texture_bytes();
	check(texture == u64{2} * codepage::bitmap_width * codepage::bitmap_height);
	for (usz line = 0; line < 15; ++line)
	{
		// Six lines fill the cells, so the next ones need the older lines' cells to be at rest.
		for (u64 frame = 0; frame < glyph_cells::rest_frames; ++frame)
			f.next_frame();
		std::string shown;
		check(pbd::corner_chat::display_text(blocks_line(char32_t{0x10000} + static_cast<char32_t>(line * 70 * 0x100), 70), shown, 120));
		const auto text = utf8_to_u32string(shown);
		check(text.size() == 70);
		check(f.drawn(text) == std::u32string(70, 0));
		f.draw_waiting();
		check(f.drawn(text) == std::u32string(70, font::fallback_glyph));
	}
	check(f.texture_bytes() == texture && f.built == 1 && f.batches == 15);
}

PBD_TEST(PbdOverlayText, EveryBlockOfUnicodeFitsTheSameTexture)
{
	test_font f;
	for (char32_t page = 0; page <= 0x10ff; ++page)
	{
		const char32_t c = page << 8 | 0x41;
		if (f.drawn(c) != c)
			f.draw_waiting();
		check(f.drawn(c) == (is_missing(c) ? font::fallback_glyph : c));
	}
	check(f.texture_bytes() == u64{1 + f.built} * codepage::bitmap_width * codepage::bitmap_height);
	check(f.built == 7);
	check(f.drawn(U'A') == U'A');
}

PBD_TEST(PbdOverlayText, ALineOfMoreCharactersThanCellsDrawsTheFallbackForTheRest)
{
	test_font f;
	std::u32string text;
	for (char32_t c = 0x4E00; c < 0x4E00 + 5000; ++c)
		text += c;
	f.drawn(text);
	f.draw_waiting();
	const auto shown = f.drawn(text);
	const usz cells = f.get_cells().size();
	check(cells >= 400 && shown.substr(0, cells) == text.substr(0, cells));
	check(shown.substr(cells) == std::u32string(text.size() - cells, font::fallback_glyph));
}

PBD_TEST(PbdOverlayText, ANewCharacterTakesTheCellUnusedLongest)
{
	test_cells cells;
	const char32_t first = 0x4E00, end = first + static_cast<char32_t>(cells.size()), next = 0xAC00;
	for (char32_t c = first; c < end; ++c)
		check(!cells.shows(c));
	cells.draw_waiting();
	for (char32_t c = first; c < end; ++c)
		check(cells.shows(c));
	const auto bitmap = cells.bitmap();

	// Every cell is on screen: the new character has none, and the text keeps its own.
	f32 x = 0.f, y = 0.f;
	check(!cells.get_char(next, x, y) && x == 0.f);
	for (u64 frame = 0; frame < glyph_cells::rest_frames; ++frame)
	{
		cells.draw_waiting();
		for (char32_t c = first; c < end; ++c)
			check(c == first + 7 || cells.shows(c));
	}
	check(cells.bitmap() == bitmap);

	// One character has left the screen, and the new one takes its cell alone.
	const u64 revision = cells.revision();
	check(!cells.shows(next));
	cells.draw_waiting();
	check(cells.shows(next) && cells.revision() == revision + 1);
	for (char32_t c = first; c < end; ++c)
		check(c == first + 7 || cells.shows(c));
	check(cells.get_char(first + 7, x, y) == std::nullopt);
}

PBD_TEST(PbdOverlayText, ARefusedGlyphJobLeavesMissingCharactersAndTheNextBatchCanDraw)
{
	// Copying the draw function into the async state fails before the task can run.
	struct refused
	{
		refused() = default;
		refused(refused&&) = default;
		refused(const refused&)
		{
			throw std::bad_alloc{};
		}
		std::vector<glyph_cells::glyph> operator()(const std::u32string&) const
		{
			return {};
		}
	};
	for (const bool launch : {true, false})
	{
		test_cells cells;
		f32 x = 0.f, y = 0.f;
		check(cells.get_char(U'甲', x, y) && cells.get_char(U'乙', x, y));
		if (launch)
			check(cells.next_frame(refused{}));
		else
		{
			check(!cells.next_frame([](const std::u32string&) -> std::vector<glyph_cells::glyph>
				{
					throw std::bad_alloc{};
				}));
			cells.finish_batch();
			check(cells.next_frame({}));
		}
		check(!cells.get_char(U'甲', x, y) && !cells.get_char(U'乙', x, y));
		check(cells.revision() == 0 && !cells.shows(U'丙'));
		cells.draw_waiting();
		check(cells.shows(U'丙') && cells.revision() == 1);
	}
}

PBD_TEST(PbdOverlayText, FramesGoOnWhileCharactersAreDrawn)
{
	std::atomic<usz> batches = 0;
	std::promise<void> release;
	const auto released = release.get_future().share();
	test_cells cells;
	pbd::test::release_on_exit unblock([&]
		{
			release.set_value();
		});
	const auto slow = [&, released](const std::u32string& text)
	{
		++batches;
		released.wait();
		std::vector<glyph_cells::glyph> out;
		for (const char32_t c : text)
			out.push_back(fake_glyph(c));
		return out;
	};

	check(!cells.shows(U'\u3042'));
	for (usz frame = 0; frame < 100; ++frame)
	{
		check(!cells.next_frame(slow));
		check(!cells.shows(U'\u3042') && !cells.shows(U'\uD55C'));
	}
	check(batches <= 1);
	unblock.finish();
	cells.finish_batch();
	check(cells.next_frame(slow));
	check(cells.shows(U'\u3042') && !cells.shows(U'\uD55C'));
	cells.finish_batch();
	check(cells.next_frame(slow));
	check(cells.shows(U'\u3042') && cells.shows(U'\uD55C') && batches == 2);
}

PBD_TEST(PbdOverlayText, KeptTextIsCompiledAgainOnceItsCharactersAreDrawn)
{
	struct test_label final : rsx::overlays::overlay_element
	{
		test_font& f;

		test_label(test_font& f)
			: overlay_element(400, 40), f(f)
		{
			set_unicode_text(U"\u5F37");
		}

		font* get_font() const override
		{
			return &f;
		}
	};

	test_font f;
	rsx::overlays::vertical_layout box;
	box.set_size(400, 40);
	std::unique_ptr<rsx::overlays::overlay_element> label = std::make_unique<test_label>(f);
	box.add_element(label);
	const auto text_height = [&]
	{
		f32 height = 0.f;
		for (const auto& command : box.get_compiled().draw_commands)
			if (command.config.font_ref)
				height = command.verts[2].values[1] - command.verts[0].values[1];
		return height;
	};
	check(text_height() == 0.f && box.is_compiled());
	f.draw_waiting();
	check(!box.is_compiled());
	check(text_height() > 0.f && box.is_compiled());
}

PBD_TEST(PbdOverlayText, TheScriptsPackedBeforeTheFirstFrameHavePages)
{
	std::set<char32_t> preloaded;
	for (const char32_t c : rsx::overlays::pbd_ui::preloaded_pages)
		preloaded.insert(c >> 8);
	for (char32_t page = 0; page <= 0x10ff; ++page)
		check(font::is_page(page) == preloaded.contains(page));
}

PBD_TEST(PbdOverlayText, ACharacterItsPageLacksIsDrawnAlone)
{
	// The bundled fonts have the dashes and quotation marks of the punctuation page, not the euro, won and reference marks.
	test_font f;
	f.lacking = {U'\u20AC', U'\u20A9', U'\u203B'};
	f.missing = {0x03};
	f.preload(U'\u2026');
	check(f.drawn(U"5\u20AC \u2026 \u203B \u20A9 \u03A9") == std::u32string_view(U"5\0 \u2026 \0 \0 \0", 10));
	f.draw_waiting();
	check(f.drawn(U"5\u20AC \u2026 \u203B \u20A9 \u03A9") == U"5\u20AC \u2026 \u203B \u20A9 \u03A9");
	// A page no font file covers is looked for once.
	check(f.built == 3);
}

PBD_TEST(PbdOverlayText, JoinersAndVariationSelectorsTakeNoPlace)
{
	test_font f;
	for (const char32_t c : {U'\u200B', U'\u200D', U'\u200F', U'\uFE00', U'\uFE0F'})
	{
		f32 x = 7.f, y = 3.f;
		const auto quad = f.get_char(c, x, y);
		check(x == 7.f && y == 3.f && quad.x0 == x && quad.x1 == x && quad.y0 == quad.y1);
	}
	check(f.built == 0);
}

PBD_TEST(PbdOverlayText, AnUploadLargerThanTheHeapIsRefused)
{
	// 64 KiB growing to at most 1 MiB, like the upload heap growing to its pool limit.
	constexpr usz limit = 0x100000;
	capped_heap heap(0x10000, limit);
	for (const usz size : {usz{0x100}, usz{0x8000}, usz{0x10000}, usz{0x40000}, usz{0xfff00}, limit, limit + 1, limit * 2, usz{1} << 40})
	{
		const auto offset = heap.try_alloc<512>(size);
		check(offset.has_value() == (utils::align(size, 512) <= limit));
		check(!offset || *offset + size <= heap.size());
		check(heap.size() <= limit);
	}
}

PBD_TEST(PbdOverlayText, AnUnreadablePortraitLeavesRoomForTheSlotNumber)
{
	// The file has both markers required by the local portrait reader.
	const std::vector<u8> bytes{0xff, 0xd8, 0xff, 0xd9};
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / "costume-77.jpg";
	std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	pbd::costume_select::card card{};
	card.picture = std::make_shared<const std::vector<u8>>(pbd::custom_files::picture(path));
	check(*card.picture == bytes);
	using rsx::overlays::pbd_ui::costume::thumbnail;
	check(!thumbnail(card));
	check(!thumbnail(card), "a cached decode failure is still unusable");
}

PBD_TEST(PbdOverlayText, MeasuredValuesKeepTheirLeadingSpaceAndMarkedRun)
{
	using namespace rsx::overlays;
	using namespace rsx::overlays::pbd_ui;
	test_font f;
	layer out;
	const f32 right = 300.f;
	const f32 x = right - text_width(&f, U" +3");
	out.draw_text(&f, white, x, 20.f, U" +");
	out.draw_text(&f, gold, x + text_width(&f, U" +"), 20.f, U"3");
	compiled_resource panel;
	out.flush(panel);
	check(panel.draw_commands.size() == 2);
	check(panel.draw_commands[0].verts.front().x() == x + text_width(&f, U" "));
	check(panel.draw_commands[1].verts.front().x() == right - text_width(&f, U"3"));
}
