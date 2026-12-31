#include "stdafx.h"
#include "overlay_glyph_cells.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace rsx
{
	namespace overlays
	{
		// A quarter more than the font's height: ideographs fill it, and some symbols and box drawing characters pass it.
		static u32 cell_size(f32 size_px)
		{
			return std::min(static_cast<u32>(size_px) * glyph_cells::oversample * 5 / 4 + 3, glyph_cells::bitmap_width);
		}

		glyph_cells::glyph_cells(f32 size_px)
			: m_size_px(size_px), m_cells(usz{bitmap_width / cell_size(size_px)} * (bitmap_height / cell_size(size_px)))
		{
		}

		bool glyph_cells::draw(const std::vector<u8>& ttf_data, char32_t c, f32 size_px, glyph& out)
		{
			stbtt_fontinfo info;
			if (!stbtt_InitFont(&info, ttf_data.data(), stbtt_GetFontOffsetForIndex(ttf_data.data(), 0)) || !stbtt_FindGlyphIndex(&info, c))
				return false;

			const u32 side = cell_size(size_px);
			out.pixels.assign(usz{side} * side, 0);
			stbtt_pack_context context;
			bool packed = false;
			if (stbtt_PackBegin(&context, out.pixels.data(), side, side, 0, 1, nullptr))
			{
				stbtt_PackSetOversampling(&context, oversample, oversample);
				packed = stbtt_PackFontRange(&context, ttf_data.data(), 0, size_px, c, 1, &out.info) != 0;
				stbtt_PackEnd(&context);
			}
			if (!packed)
				out.pixels.clear();
			return packed;
		}

		std::optional<stbtt_aligned_quad> glyph_cells::get_char(char32_t c, f32& x_advance, f32& y_advance)
		{
			std::lock_guard lock(m_mutex);
			auto found = m_index.find(c);
			if (found == m_index.end())
			{
				const auto oldest = std::min_element(m_cells.begin(), m_cells.end(), [](const cell& a, const cell& b)
					{
						return a.last_used < b.last_used;
					});
				if (m_frame - oldest->last_used < rest_frames)
					return std::nullopt;
				m_index.erase(oldest->c);
				*oldest = {.c = c};
				found = m_index.emplace(c, oldest - m_cells.begin()).first;
				m_wanted += c;
			}

			cell& at = m_cells[found->second];
			at.last_used = m_frame;
			if (at.missing)
				return std::nullopt;

			stbtt_aligned_quad quad{};
			if (at.drawn)
			{
				stbtt_GetPackedQuad(&at.info, bitmap_width, bitmap_height, 0, &x_advance, &y_advance, &quad, false);
				return quad;
			}
			quad.x0 = x_advance;
			quad.x1 = x_advance += m_size_px;
			quad.y0 = quad.y1 = y_advance;
			return quad;
		}

		bool glyph_cells::next_frame(const draw_function& draw_text)
		{
			std::lock_guard lock(m_mutex);
			++m_frame;
			// A failed batch must release every placeholder and invalidate text that used it.
			const auto missing = [&]
			{
				for (const auto c : m_in_drawing)
					place(c, {});
			};
			bool changed = false;
			if (m_drawing.valid())
			{
				if (m_drawing.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
					return false;
				try
				{
					const auto drawn = m_drawing.get();
					for (usz i = 0; i < m_in_drawing.size(); ++i)
					{
						if (i < drawn.size())
							place(m_in_drawing[i], drawn[i]);
						else
							place(m_in_drawing[i], {});
					}
				}
				catch (...)
				{
					missing();
				}
				changed = true;
			}
			if (!m_wanted.empty())
			{
				m_in_drawing = std::exchange(m_wanted, {});
				try
				{
					// The Windows build's standard library does not catch for a task, so an error there would end the game.
					m_drawing = std::async(std::launch::async, [draw_text, text = m_in_drawing]() -> std::vector<glyph>
						{
							try
							{
								return draw_text(text);
							}
							catch (...)
							{
								return {};
							}
						});
				}
				catch (...)
				{
					missing();
					changed = true;
				}
			}
			return changed;
		}

		void glyph_cells::place(char32_t c, const glyph& drawn)
		{
			const auto found = m_index.find(c);
			if (found == m_index.end())
				return;

			cell& at = m_cells[found->second];
			at.drawn = !drawn.pixels.empty();
			at.missing = drawn.pixels.empty();
			if (at.missing)
				return;

			m_bitmap.resize(usz{bitmap_width} * bitmap_height);
			const u32 side = cell_size(m_size_px), columns = bitmap_width / side;
			const u32 x = static_cast<u32>(found->second % columns) * side, y = static_cast<u32>(found->second / columns) * side;
			for (u32 row = 0; row < side; ++row)
				std::copy_n(drawn.pixels.begin() + usz{row} * side, side, m_bitmap.begin() + usz{y + row} * bitmap_width + x);
			at.info = drawn.info;
			at.info.x0 += x;
			at.info.x1 += x;
			at.info.y0 += y;
			at.info.y1 += y;
			++m_revision;
		}
	} // namespace overlays
} // namespace rsx
