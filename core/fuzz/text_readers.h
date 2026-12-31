#pragma once

namespace pbd::fuzz
{
	// Which reader the first byte of an input to text.cpp picks. The seeds name the same numbers.
	enum class reader : unsigned char
	{
		json,
		watch_screen,
		chat,
		rematch,
		costumes,
		drawn_costume,
		player_plates,
		base64,
		menu_panel,
		paired_start,
		match_bind,
		set_channel,
		network_path,
		search_badge,
		replay_set,
		match_return,
		customize,
		capsule_looks,
		placements,
		rank_values,
		rank_table,
		stakes_word,
		count
	};
} // namespace pbd::fuzz
