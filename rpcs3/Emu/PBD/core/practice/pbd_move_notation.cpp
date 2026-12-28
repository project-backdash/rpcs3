#include "Emu/PBD/core/practice/pbd_move_notation.h"

#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <array>
#include <cstdint>

namespace pbd::move_list
{
	namespace
	{
		// The command glyphs in order, as text or as the overlay's glyph tokens.
		std::string notation(std::u16string_view glyphs, bool tokens)
		{
			static constexpr std::array<const char*, 8> directions{"d/b", "d", "d/f", "b", "f", "u/b", "u", "u/f"};
			static constexpr std::array<const char*, 8> held{"D/B", "D", "D/F", "B", "F", "U/B", "U", "U/F"};
			// The overlay's arrow sprites for the same order, as a fighter facing right reads them (f is right).
			static constexpr std::array<const char*, 8> arrows{"arrow_dl", "arrow_d", "arrow_dr", "arrow_l", "arrow_r", "arrow_ul", "arrow_u", "arrow_ur"};
			std::string out;
			enum class last
			{
				other,
				direction,
				button
			} previous = last::other;
			for (const char16_t code : glyphs)
			{
				if (code >= 0xe000 && code <= 0xe00f)
				{
					if (previous != last::other)
						out += ' ';
					const bool hold = code >= 0xe008;
					const std::uint32_t index = (code - 0xe000u) & 7u;
					if (tokens)
						out += std::string(hold ? "{held:" : "{") + arrows[index] + "}";
					else
						out += hold ? held[index] : directions[index];
					previous = last::direction;
				}
				else if (code >= 0xe015 && code <= 0xe023)
				{
					if (previous == last::direction)
						out += '+';
					else if (previous == last::button)
						out += ' ';
					const std::uint32_t mask = code - 0xe014u;
					if (tokens)
						// The four-button cluster with the pressed ones lit, as the command history draws buttons.
						out += "{cluster_" + std::to_string(mask) + "}";
					else
					{
						bool first = true;
						for (std::uint32_t button = 1; button <= 4; ++button)
							if (mask & (1u << (button - 1)))
							{
								if (!first)
									out += '+';
								out += static_cast<char>('0' + button);
								first = false;
							}
					}
					previous = last::button;
				}
				else if (code >= 0xe000 && code <= 0xf8ff)
					previous = last::other;
				else
				{
					// The label's own text (commas, "+", letters): UTF-8, surrogates left out. A brace would read as a
					// token, so it is left out of the tokens.
					if (tokens && (code == '{' || code == '}'))
						continue;
					if (code < 0xd800 || code > 0xdfff)
						pbd::json::append_utf8(out, code);
					previous = last::other;
				}
			}
			// One space between words, none at the ends or before a comma.
			std::string tidy;
			for (const char c : out)
			{
				if (c == ' ' && (tidy.empty() || tidy.back() == ' '))
					continue;
				if (c == ',' && !tidy.empty() && tidy.back() == ' ')
					tidy.pop_back();
				tidy += c;
			}
			while (!tidy.empty() && tidy.back() == ' ')
				tidy.pop_back();
			return tidy;
		}
	} // namespace

	std::string notation_text(std::u16string_view glyphs)
	{
		return notation(glyphs, false);
	}

	std::string notation_glyphs(std::u16string_view glyphs)
	{
		return notation(glyphs, true);
	}
} // namespace pbd::move_list
