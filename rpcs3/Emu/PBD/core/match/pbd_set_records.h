#pragma once

#include "Emu/PBD/core/match/pbd_set_manifest.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

// The records and ranks a set shows for the fighters that are really played. Display only.
namespace pbd::set_channel
{
	// An in-game set's decided games by the row each side played (left, right), counted once a command confirms each.
	using set_tally = std::array<std::array<game_record, max_character_row + 1>, 2>;

	// Each character row's base character as the game's character row table names it (the value the select and a game
	// start's "fighter" read), so all costumes of a character share one record.
	using row_characters = std::array<std::uint16_t, max_character_row + 1>;

	// What the PLAYER DATA bar shows for each side: the record from before this set plus this set's games with that
	// character; none shows zeros.
	std::array<std::optional<game_record>, 2> shown_records(const manifest& set, const set_tally& tally, const std::array<std::uint32_t, 2>& rows,
		const row_characters* characters = nullptr);
	// Folds a finished set's games into an in-game record table, each row into its character's entry and never into two
	// entries.
	void fold_games(std::vector<record_group>& table, const std::array<game_record, max_character_row + 1>& games,
		const row_characters* characters = nullptr);
	// Rank groups use the service's character rows: shared native fighter IDs must not merge distinct Ranked characters.
	// With a table, an unranked character is rank 0 even after another character's ranked plate was shown.
	std::uint32_t shown_rank(const fighter& player, std::uint32_t row);
} // namespace pbd::set_channel
