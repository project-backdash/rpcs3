#include "Emu/PBD/core/match/pbd_set_records.h"

#include <algorithm>
#include <cstddef>

namespace pbd::set_channel
{
	namespace
	{
		// The entry of `table` that holds `row`, or none.
		const record_group* record_group_of(const std::vector<record_group>& table, std::uint32_t row)
		{
			for (const auto& group : table)
				if (std::find(group.rows.begin(), group.rows.end(), row) != group.rows.end())
					return &group;
			return nullptr;
		}

		// The rows whose games count as `row`'s character: its table entry, and with `characters` every costume of the same
		// base character.
		struct counted_rows
		{
			std::array<bool, max_character_row + 1> rows{};
			const record_group* entry = nullptr;
		};
		counted_rows counted_rows_of(const std::vector<record_group>& table, std::uint32_t row, const row_characters* characters)
		{
			const auto same = [&](std::uint32_t other)
			{
				return other == row || (characters && (*characters)[other] == (*characters)[row]);
			};
			counted_rows out;
			out.entry = record_group_of(table, row);
			for (const auto& group : table)
				if (!out.entry && std::any_of(group.rows.begin(), group.rows.end(), same))
					out.entry = &group;
			for (std::uint32_t other = 0; other <= max_character_row; ++other)
				out.rows[other] = same(other);
			if (out.entry)
				for (const auto other : out.entry->rows)
					out.rows[other] = true;
			return out;
		}
	} // namespace

	std::array<std::optional<game_record>, 2> shown_records(const manifest& set, const set_tally& tally, const std::array<std::uint32_t, 2>& rows,
		const row_characters* characters)
	{
		using pbd::game_profile::shown;
		std::array<std::optional<game_record>, 2> out;
		const std::array<const fighter*, 2> players{&set.left, &set.right};
		const std::array<std::uint32_t, 2> games{set.games.left, set.games.right};
		for (std::size_t player = 0; player < 2; ++player)
		{
			game_record base, added;
			if (!in_game(set))
			{
				if (!players[player]->record)
					continue;
				base = *players[player]->record;
				added = {games[player], games[player ^ 1]};
			}
			else
			{
				if (!players[player]->records || rows[player] > max_character_row)
					continue;
				const auto counted = counted_rows_of(*players[player]->records, rows[player], characters);
				if (counted.entry)
					base = counted.entry->record;
				for (std::uint32_t row = 0; row <= max_character_row; ++row)
					if (counted.rows[row])
					{
						added.wins += tally[player][row].wins;
						added.losses += tally[player][row].losses;
					}
			}
			out[player] = game_record{shown(base.wins, added.wins), shown(base.losses, added.losses)};
		}
		return out;
	}

	void fold_games(std::vector<record_group>& table, const std::array<game_record, max_character_row + 1>& games,
		const row_characters* characters)
	{
		using pbd::game_profile::shown;
		for (std::uint32_t row = 0; row <= max_character_row; ++row)
		{
			if (!games[row].wins && !games[row].losses)
				continue;
			const auto* entry = counted_rows_of(table, row, characters).entry;
			const std::size_t at = entry ? static_cast<std::size_t>(entry - table.data()) : table.size();
			if (!entry)
				table.push_back({{row}, {}});
			else if (std::find(entry->rows.begin(), entry->rows.end(), row) == entry->rows.end())
				table[at].rows.push_back(row);
			auto& group = table[at];
			group.record = {shown(group.record.wins, games[row].wins), shown(group.record.losses, games[row].losses)};
		}
	}

	std::uint32_t shown_rank(const fighter& player, std::uint32_t row)
	{
		if (!player.ranks)
			return player.rank;
		if (row > max_character_row)
			return 0;
		for (const auto& group : *player.ranks)
			for (const auto other : group.rows)
				if (other == row)
					return group.rank;
		return 0;
	}
} // namespace pbd::set_channel
