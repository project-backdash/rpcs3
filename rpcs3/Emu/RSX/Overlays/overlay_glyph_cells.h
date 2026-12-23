#pragma once

#include "util/types.hpp"

#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <stb_truetype.h>

namespace rsx
{
	namespace overlays
	{
		// The characters a font draws one at a time, in the cells of one bitmap: CJK, Hangul, symbols and every other block too
		// large or too rare to pack whole. Text of any length and script costs the same memory, since a new character takes the
		// cell that was drawn longest ago, and each character comes from the first font file that has it. Reading a font file
		// takes longer than a frame, so the characters are drawn on another thread and shown a frame or two later.
		class glyph_cells
		{
		public:
			static constexpr u32 bitmap_width = 1024;
			static constexpr u32 bitmap_height = 1024;
			static constexpr u32 oversample = 2;
			// Frames a character keeps its cell after text last asked for it, so text composed every frame never loses one.
			static constexpr u64 rest_frames = 120;

			struct glyph
			{
				std::vector<u8> pixels; // one cell, or empty when no font file has the character
				stbtt_packedchar info{};
			};
			// Draws each character of the text. Runs on another thread.
			using draw_function = std::function<std::vector<glyph>(const std::u32string&)>;

			explicit glyph_cells(f32 size_px);

			// Draws one character of a font file into a cell. False when the file does not have it.
			static bool draw(const std::vector<u8>& ttf_data, char32_t c, f32 size_px, glyph& out);

			// The character's quad on the bitmap, or an empty one as wide as an ideograph while it is being drawn. None when no
			// font file has it or every cell is in use.
			std::optional<stbtt_aligned_quad> get_char(char32_t c, f32& x_advance, f32& y_advance);

			// Starts a presented frame: puts the characters drawn since the last one in their cells and has the new ones drawn.
			// True when characters text waited for are ready.
			bool next_frame(const draw_function& draw_text);

			// The bitmap, empty until the first character is placed, and a count that moves when it changes.
			const std::vector<u8>& bitmap() const
			{
				return m_bitmap;
			}
			u64 revision() const
			{
				return m_revision;
			}
			usz size() const
			{
				return m_cells.size();
			}

		protected:
			std::future<std::vector<glyph>> m_drawing; // one batch at a time

		private:
			struct cell
			{
				char32_t c = 0;
				bool drawn = false, missing = false;
				u64 last_used = 0;
				stbtt_packedchar info{};
			};

			const f32 m_size_px;
			std::mutex m_mutex; // text is measured on other threads than the one that draws it
			std::vector<cell> m_cells;
			std::unordered_map<char32_t, usz> m_index;
			std::u32string m_wanted, m_in_drawing;
			std::vector<u8> m_bitmap;
			u64 m_frame = rest_frames;
			u64 m_revision = 0;

			void place(char32_t c, const glyph& drawn);
		};
	} // namespace overlays
} // namespace rsx
