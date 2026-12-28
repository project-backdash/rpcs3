#pragma once

#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <algorithm>
#include <string>
#include <string_view>

// A player's name in the launcher's files and in a recording.
namespace pbd::player_name
{
	// In bytes: the width of the game's own name field.
	inline constexpr std::size_t max_bytes = pbd::game_profile::shown_units;

	// Whether a set may give a player this name, which both games write into their player records: ASCII letters and digits,
	// spaces and the marks _ . -
	inline bool allowed(const pbd::json::json_value* value)
	{
		constexpr std::string_view marks = " _.-";
		return pbd::json::plain_text(value, 1, max_bytes) && std::all_of(value->text.begin(), value->text.end(), [&](char c)
															 {
																 return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
																        marks.find(c) != std::string_view::npos;
															 });
	}

	// A name that is only drawn, as the picture takes it: the start of one that is too long, which older recordings may hold,
	// and nobody for a value that is no text or has control characters. A character is never split.
	inline std::string shown(const pbd::json::json_value* value)
	{
		if (!value || !pbd::json::plain_text(value, 1, value->text.size()))
			return {};
		auto end = std::min(value->text.size(), max_bytes);
		while (end < value->text.size() && (static_cast<unsigned char>(value->text[end]) & 0xc0) == 0x80)
			--end;
		return value->text.substr(0, end);
	}
} // namespace pbd::player_name
