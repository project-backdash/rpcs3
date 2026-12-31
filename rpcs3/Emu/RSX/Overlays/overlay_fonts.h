// Modified by Project Backdash, 2026-12-20 to 2026-12-24.
#pragma once

#include "util/types.hpp"
#include "overlay_glyph_cells.h"
#include "overlay_utils.h"

#include <bitset>
#include <memory>
#include <mutex>
#include <vector>

// STB_IMAGE_IMPLEMENTATION and STB_TRUETYPE_IMPLEMENTATION defined externally
#include <stb_image.h>
#include <stb_truetype.h>

namespace rsx
{
	namespace overlays
	{
		enum class language_class
		{
			default_ = 0,   // Typically latin-1, extended latin, hebrew, arabic and cyrillic
			cjk_base = 1,   // The thousands of CJK glyphs occupying pages 2E-9F
			hangul = 2      // Korean jamo
		};

		struct glyph_load_setup
		{
			std::vector<std::string> font_names;
			std::vector<std::string> lookup_font_dirs;
		};

		// Each 'page' holds an indexed block of 256 code points
		// The BMP (Basic Multilingual Plane) has 256 allocated pages but not all are necessary
		// While there are supplementary planes, the BMP is the most important thing to support
		struct codepage
		{
			static constexpr u32 bitmap_width = 1024;
			static constexpr u32 bitmap_height = 1024;
			static constexpr u32 char_count = 256; // 16x16 grid at max 48pt
			static constexpr u32 oversample = 2;

			std::vector<stbtt_packedchar> pack_info;
			std::vector<u8> glyph_data;
			std::bitset<char_count> has_glyph; // by low byte: the font file has the character
			char32_t glyph_base = 0;
			f32 sampler_z = 0.f;

			void initialize_glyphs(char32_t codepage_id, f32 font_size, const std::vector<u8>& ttf_data);
			stbtt_aligned_quad get_char(char32_t c, f32& x_advance, f32& y_advance);
		};

		class font
		{
		private:
			f32 size_pt = 12.f;
			f32 size_px = 16.f; // Default font 12pt size
			f32 em_size = 0.f;
			std::string font_name;

			// Guards the pages and their lookup: text is measured on other threads than the one that draws it. Recursive, because
			// loading the first page measures a letter of it. A loaded page never changes or moves.
			mutable std::recursive_mutex m_pages_mutex;
			std::vector<std::pair<char32_t, std::unique_ptr<codepage>>> m_glyph_map;
			// Pages no font file covers. They draw the fallback glyph rather than searching the font folders again every frame.
			std::vector<char32_t> m_unavailable_pages;
			bool initialized = false;
			glyph_cells m_cells; // layer 0 of the texture; the pages follow it

			struct
			{
				char32_t codepage_id = 0;
				codepage* page = nullptr;
			}
			codepage_cache;

			static char32_t get_page_id(char32_t c) { return c >> 8; }
			static language_class classify(char32_t codepage_id);
			glyph_load_setup get_glyph_files(language_class class_) const;
			// Reads the font files of a class in order until `use` is done.
			void read_font_files(language_class class_, const std::function<bool(std::vector<u8>& bytes, const std::string& path)>& use) const;
			codepage* codepage_for(char32_t c);

		protected:
			// Reads the font file that covers c and packs the page holding it. Null when no font file is found.
			virtual std::unique_ptr<codepage> load_codepage(char32_t c) const;
			// Draws each character from the first font file that has it.
			virtual std::vector<glyph_cells::glyph> draw_glyphs(const std::u32string& text) const;

		public:
			// Drawn for a character no font file has.
			static constexpr char32_t fallback_glyph = U'?';

			// Whether a block is packed whole, on a 1 MiB page: Latin, Latin Extended, Greek, Cyrillic and punctuation, whose
			// text uses most of a block. The characters of any other block, and those a page's font file lacks, share the glyph
			// cells.
			static bool is_page(char32_t codepage_id);
			// Moves when glyphs text waited for are ready and when a cell gets another character. Text kept compiled between frames
			// is compiled again then.
			static u64 text_revision();

			font(std::string_view ttf_name, f32 size);
			virtual ~font() = default;

			// Starts a presented frame (glyph_cells::next_frame).
			void next_frame();

			// Packs the page holding c before the first frame needs it.
			void preload(char32_t c);

			stbtt_aligned_quad get_char(char32_t c, f32& x_advance, f32& y_advance);

			std::vector<vertex> render_text_ex(f32& x_advance, f32& y_advance, const char32_t* text, usz char_limit, u16 max_width, bool wrap);

			std::vector<vertex> render_text(const char32_t* text, u16 max_width = -1, bool wrap = false);

			void get_char_offset(f32& loc_x, f32& loc_y, const char32_t* text, usz max_length, u16 max_width = -1, bool wrap = false);

			bool matches(std::string_view name, int size) const { return static_cast<int>(size_pt) == size && font_name == name; }
			std::string_view get_name() const { return font_name; }
			f32 get_size_pt() const { return size_pt; }
			f32 get_size_px() const { return size_px; }
			f32 get_em_size() const { return em_size; }

			// Renderer info
			size3u get_glyph_data_dimensions() const
			{
				std::lock_guard lock(m_pages_mutex);
				return {codepage::bitmap_width, codepage::bitmap_height, ::size32(m_glyph_map) + 1};
			}
			const std::vector<u8>& get_glyph_data() const;
			// Layer 0, which changes while the texture keeps its size.
			const glyph_cells& get_cells() const
			{
				return m_cells;
			}
		};

		// TODO: Singletons are cancer
		class fontmgr
		{
		private:
			std::vector<std::unique_ptr<font>> fonts;
			static fontmgr* m_instance;
			static inline std::mutex m_mutex; // overlays look fonts up on other threads than the one that draws them

			font* find(std::string_view name, int size)
			{
				for (const auto& f : fonts)
				{
					if (f->matches(name, size))
						return f.get();
				}

				fonts.push_back(std::make_unique<font>(name, static_cast<f32>(size)));
				return fonts.back().get();
			}

		public:

			fontmgr() = default;
			~fontmgr()
			{
				if (m_instance)
				{
					delete m_instance;
					m_instance = nullptr;
				}
			}

			static font* get(std::string_view name, int size)
			{
				std::lock_guard lock(m_mutex);
				if (m_instance == nullptr)
					m_instance = new fontmgr;

				return m_instance->find(name, size);
			}

			// Starts a presented frame, before its overlays are drawn.
			static void next_frame()
			{
				std::lock_guard lock(m_mutex);
				if (m_instance == nullptr)
					return;

				for (const auto& f : m_instance->fonts)
					f->next_frame();
			}
		};
	}
}
