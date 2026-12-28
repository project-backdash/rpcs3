#pragma once

#include <string>
#include <string_view>

namespace pbd::move_list
{
	// A move list command's private-use glyphs as move notation in UTF-8, e.g. "d/f+1".
	std::string notation_text(std::u16string_view glyphs);
	// The same command in the overlay's glyph tokens, e.g. "{arrow_dr}+{cluster_1}".
	std::string notation_glyphs(std::u16string_view glyphs);
} // namespace pbd::move_list
