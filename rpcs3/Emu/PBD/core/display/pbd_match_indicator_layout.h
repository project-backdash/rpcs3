#pragma once

#include "Emu/PBD/core/display/pbd_match_indicator_view.h"
#include "Emu/PBD/core/display/pbd_overlay_fit.h"
#include "Emu/PBD/core/practice/pbd_practice_indicators.h"

#include <array>
#include <optional>
#include <span>

namespace pbd::match_indicators
{
	struct block
	{
		picture sides{};
		std::array<bool, 2> history{};
		bool operator==(const block&) const = default;
	};

	// Practice's player is the first actor, which owns the left life bar on either side of the dummy.
	constexpr block training(const practice::punish::indicators& row, std::array<bool, 2> history) noexcept
	{
		using practice::punish::label;
		return {{{{row.hits, row.damage, row.event == label::punish, row.event == label::counter}, {}}}, history};
	}

	// match-font3-v1.png is made only on the player's machine. Its cells have transparent margins.
	// Use the bounds of the black outline, so spacing and right alignment are independent of padding.
	namespace font3
	{
		inline constexpr u32 width = 1024, height = 256;
		enum part : u32
		{
			hit = 10,
			combo,
			damage,
			punish,
			counter,
			count
		};
		struct box
		{
			u32 x, y, w, h;
		};
		constexpr box cell(u32 id) noexcept
		{
			switch (id)
			{
			case hit: return {0, 96, 224, 80};
			case combo: return {224, 96, 400, 80};
			case damage: return {624, 96, 400, 80};
			case punish: return {0, 176, 512, 80};
			case counter: return {512, 176, 512, 80};
			default: return {96 * id, 0, 96, 96};
			}
		}
		using sheet = std::array<box, count>;
		inline std::optional<sheet> measure(std::span<const std::uint8_t> rgba) noexcept
		{
			if (rgba.size() != width * height * 4)
				return {};
			sheet out{};
			for (u32 id = 0; id < count; ++id)
			{
				const auto at = cell(id);
				u32 left = width, top = height, right = 0, bottom = 0;
				for (u32 y = at.y; y < at.y + at.h; ++y)
					for (u32 x = at.x; x < at.x + at.w; ++x)
						if (rgba[(y * width + x) * 4 + 3])
						{
							left = (std::min)(left, x);
							top = (std::min)(top, y);
							right = (std::max)(right, x + 1);
							bottom = (std::max)(bottom, y + 1);
						}
				if (!right || left == at.x || right == at.x + at.w || top == at.y || bottom == at.y + at.h || bottom - top < 16)
					return {};
				out[id] = {left, top, right - left, bottom - top};
			}
			return out;
		}

		// Baselines and ink sizes in the 1920 by 1080 picture. The 4:3 views share the input history's anchor.
		inline constexpr float edge = 86.f, inset = 307.f, gap = 14.f, unit = 2.f / 3.f;
		inline constexpr float hits_y = 358.f, damage_y = 409.f, punish_y = 460.f, counter_y = 562.f;
		struct quad
		{
			box source;
			float x, y, w, h;
			u32 rgb;
		};
		template <typename Draw>
		void draw_match_font3(const sheet& art, const block& view, display_shape::shape shape, Draw draw)
		{
			const auto fit = overlay_canvas::across(shape, overlay_canvas::history_line);
			for (unsigned side = 0; side < 2; ++side)
			{
				const auto& value = view.sides[side];
				const float margin = view.history[side] ? inset : edge;
				const auto row = [&](float baseline, u32 colour, u32 number, part word)
				{
					std::array<quad, 6> line{};
					u32 size = 0;
					float pen = 0.f;
					const auto append = [&](u32 id, float high)
					{
						const auto& ink = art[id];
						const float wide = high * static_cast<float>(ink.w) / static_cast<float>(ink.h);
						line[size++] = {ink, pen, baseline - high, wide, high, colour};
						pen += wide;
					};
					if (number)
					{
						if (number > 9999)
							return;
						for (u32 divisor = 1000; divisor; divisor /= 10)
							if (number >= divisor)
								append(number / divisor % 10, 44.f);
						pen += gap;
					}
					append(word, number ? 32.f : 36.f);
					if (word == hit)
					{
						pen += gap;
						append(combo, 32.f);
					}
					if (margin + pen > 960.f)
						return;
					const float start = side ? 1920.f - margin - pen : margin;
					for (u32 i = 0; i < size; ++i)
					{
						auto q = line[i];
						q.x = fit.x((start + q.x) * unit);
						q.y = fit.y(q.y * unit);
						q.w *= fit.scale * unit;
						q.h *= fit.scale * unit;
						draw(q);
					}
				};
				if (value.hits >= 2 && value.damage)
				{
					row(hits_y, 0xf6ff00, value.hits, hit);
					row(damage_y, 0xfe8000, value.damage, damage);
				}
				if (value.punish)
					row(punish_y, 0x22d0a6, 0, punish);
				else if (value.counter)
					row(counter_y, 0xfe0000, 0, counter);
			}
		}
	} // namespace font3
} // namespace pbd::match_indicators
