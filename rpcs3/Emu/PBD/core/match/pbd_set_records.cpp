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

		// An explicit record owns its rows. An unnamed costume joins the first record of its native fighter.
		const record_group* record_for(const std::vector<record_group>& table, std::uint32_t row, const row_characters* characters)
		{
			const auto* exact = record_group_of(table, row);
			if (exact || !characters)
				return exact;
			for (const auto& group : table)
				for (const auto other : group.rows)
					if ((*characters)[other] == (*characters)[row])
						return &group;
			return nullptr;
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
				const auto& table = *players[player]->records;
				const auto* entry = record_for(table, rows[player], characters);
				if (entry)
					base = entry->record;
				for (std::uint32_t row = 0; row <= max_character_row; ++row)
				{
					if (!tally[player][row].wins && !tally[player][row].losses)
						continue;
					if (entry ? record_for(table, row, characters) == entry :
						row == rows[player] || (characters && (*characters)[row] == (*characters)[rows[player]]))
					{
						added.wins += tally[player][row].wins;
						added.losses += tally[player][row].losses;
					}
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
			const auto* entry = record_for(table, row, characters);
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
