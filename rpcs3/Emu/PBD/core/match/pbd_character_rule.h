#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <cstdint>
#include <optional>

namespace pbd::character_rule
{
	enum class rule
	{
		stock,
		ban_jinpachi
	};
	inline constexpr std::uint32_t jinpachi = 34, random_cursor = 24, jinpachi_cursor = 35;
	// The first of Jinpachi's rows in the game's character table. The rule refuses every row from here on.
	inline constexpr std::uint32_t first_jinpachi_row = 81;
	// What the digests of the session's start and of a segment take in where Jinpachi is banned.
	inline constexpr std::uint32_t ban_word = 0x4a494e50u;
	inline constexpr std::uint64_t jinpachi_bit = std::uint64_t{1} << jinpachi;
	inline constexpr std::uint64_t roster_mask = (jinpachi_bit << 1) - 1;
	// The game's character availability check (the character in r3) and the return addresses of the two selection
	// readers' calls this rule answers, the second at the final confirmation.
	inline constexpr std::uint32_t availability_check = 0x59000, selection_link = 0xaf538, confirmation_link = 0xb0b6c;
	// The reader of a side's saved fighter, and the return address of its call as stock selection initializes.
	inline constexpr std::uint32_t saved_fighter_reader = 0x5aa18, saved_fighter_link = 0xb16c8;

	constexpr std::uint64_t candidates(rule policy, std::uint64_t private_mask)
	{
		return policy == rule::ban_jinpachi ? private_mask & ~jinpachi_bit : private_mask;
	}

	constexpr bool row_available(rule policy, std::uint32_t row)
	{
		return row < supported_game::character_row_count && (policy == rule::stock || row < first_jinpachi_row);
	}

	template <class Tables>
	bool cursor_available(rule policy, const Tables& table, std::uint32_t cursor)
	{
		if (cursor >= table.grid.size())
			return false;
		if (policy == rule::ban_jinpachi && cursor == jinpachi_cursor)
			return false;
		if (policy == rule::ban_jinpachi && cursor == random_cursor)
			return (table.availability & ~jinpachi_bit & roster_mask) != 0;
		const auto character = cursor == random_cursor || cursor == jinpachi_cursor ? jinpachi : table.grid[cursor].character;
		return character <= jinpachi && (table.availability & (std::uint64_t{1} << character)) != 0;
	}

	// The select can be loaded before the session's rule is known, with its cursor on a fighter the rule bans. The cursor then
	// moves the way the game skips a locked fighter, to the left neighbor, before the player sees it or presses anything.
	template <class Tables>
	std::optional<std::uint32_t> initial_cursor(rule policy, const Tables& table, std::uint32_t cursor)
	{
		if (!table.verified || cursor >= table.grid.size())
			return {};
		for (std::size_t scanned = 0; scanned < table.grid.size(); ++scanned)
		{
			if (cursor_available(policy, table, cursor))
				return cursor;
			cursor = table.grid[cursor].neighbor[2];
			if (cursor >= table.grid.size())
				return {};
		}
		return {};
	}

	// Retain an eligible seed-derived panel; otherwise use the stock roulette's forward scan. No generator is called.
	inline std::optional<std::uint32_t> initial_panel(rule policy, std::uint32_t index, std::uint64_t global_mask, std::uint64_t private_mask)
	{
		if (index > jinpachi || (global_mask & ~roster_mask) || (private_mask & ~roster_mask))
			return {};
		const auto allowed = global_mask & candidates(policy, private_mask);
		for (std::uint32_t scanned = 0; scanned <= jinpachi; ++scanned)
		{
			if (allowed & (std::uint64_t{1} << index))
				return index;
			index = index == jinpachi ? 0 : index + 1;
		}
		return {};
	}

	struct selection_plan
	{
		std::uint32_t cursor = 0, panel = 0, base = 0, row = 0;
		bool move = false, preview = false, reroute = false;
	};

	template <class Tables>
	std::optional<selection_plan> initial_selection(const Tables& table,
		std::uint32_t cursor, std::uint32_t panel, std::uint32_t base, std::uint32_t row, std::uint64_t private_mask)
	{
		if (panel > jinpachi)
			return {};
		const auto next_cursor = initial_cursor(rule::ban_jinpachi, table, cursor);
		const auto next_panel = panel == jinpachi ? initial_panel(rule::ban_jinpachi, panel, table.availability, private_mask) :
		                                            std::optional<std::uint32_t>{panel};
		if (!next_cursor || !next_panel)
			return {};
		selection_plan plan{*next_cursor, *next_panel, base, row, *next_cursor != cursor,
			*next_cursor != cursor || base == jinpachi || (row >= first_jinpachi_row && row < supported_game::character_row_count), *next_panel != panel};
		if (plan.preview)
		{
			plan.base = plan.cursor == random_cursor ? plan.panel : table.grid[plan.cursor].character;
			if (plan.base >= jinpachi || table.costumes[plan.base].rows.empty())
				return {};
			plan.row = table.costumes[plan.base].rows.front();
		}
		if (plan.base >= jinpachi || (plan.row != 0xffffffffu && !row_available(rule::ban_jinpachi, plan.row)))
			return {};
		return plan;
	}

	enum class predicate
	{
		stock,
		available,
		unavailable,
		unverified
	};
	struct call
	{
		std::uint64_t generation = 0, active_generation = 0;
		std::uint32_t owner = 0;
		std::uint64_t toc = 0;
		std::uint32_t mode = 0, scene = 0, subscene = 0, grid_mode = 0;
		std::uint64_t link = 0;
		std::uint32_t character = 0;
		std::uint64_t record = 0;
		std::uint32_t cursor = 0;
		bool pinned = false;
	};

	// The call comes from the running session's VS select, on the game's own thread.
	constexpr bool from_vs_select(const call& value)
	{
		const bool this_session = value.pinned && value.generation && value.generation == value.active_generation;
		const bool main_thread = value.owner == supported_game::main_ppu_id && value.toc == supported_game::toc;
		return this_session && main_thread && value.mode == supported_game::versus_mode && value.grid_mode == game_address::fighter_grid &&
		       value.cursor <= jinpachi_cursor;
	}

	// Only the two selection readers receive a rule override. The stage and the style-copying fighter's readers keep the
	// save's availability mask.
	constexpr predicate selection_predicate(rule policy, const call& value)
	{
		if (policy == rule::stock || value.character != jinpachi || (value.link != selection_link && value.link != confirmation_link))
			return predicate::stock;
		// Direct loading reaches the final availability call with resource_load pending; confirmation can move the pending
		// scene to select_exit and a rematch can clear the scene in the same tick, in the same order on both peers.
		const bool confirmation = value.link == confirmation_link;
		const bool scene_ok = value.scene == supported_game::scene::character_select ||
		                      (confirmation && value.scene == supported_game::scene::none &&
								  value.subscene == supported_game::scene::nothing_pending);
		const bool subscene_ok = value.subscene == supported_game::scene::nothing_pending ||
		                         (confirmation && value.scene == supported_game::scene::character_select &&
									 (value.subscene == supported_game::scene::resource_load ||
										 value.subscene == supported_game::scene::select_exit));
		const bool record_ok = value.record == game_address::select_record(0) || value.record == game_address::select_record(1);
		if (!from_vs_select(value) || !scene_ok || !subscene_ok || !record_ok)
			return predicate::unverified;
		if (value.link == confirmation_link)
			return predicate::unavailable;
		if (value.cursor == random_cursor)
			return predicate::available;
		if (value.cursor == jinpachi_cursor)
			return predicate::unavailable;
		return predicate::unverified;
	}

	// A prior game's banned fighter cannot replace the eligible cursor during stock selection initialization.
	constexpr predicate saved_character_predicate(rule policy, const call& value, std::uint32_t side)
	{
		if (policy == rule::stock || value.character != jinpachi || value.link != saved_fighter_link)
			return predicate::stock;
		const bool scene_ok = value.scene == supported_game::scene::character_select && value.subscene == supported_game::scene::nothing_pending;
		if (!from_vs_select(value) || !scene_ok || side > 1 || value.record != game_address::select_record(side) || value.cursor == jinpachi_cursor)
			return predicate::unverified;
		return predicate::unavailable;
	}
} // namespace pbd::character_rule
