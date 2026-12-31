#pragma once

#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Rank stakes supplied by the launcher. Only a game that can decide a promotion or demotion displays that stake.
// Both players and recorded viewers use the same game_values for the game's banners and promotion screen.
namespace pbd::rank_stakes
{
	using u32 = std::uint32_t;
	using u8 = std::uint8_t;
	using json_value = pbd::json::json_value;

	// What one set result does to a player's rank. place: the set places a player who had no rank yet.
	enum class event : std::uint8_t
	{
		none,
		promote,
		demote,
		place
	};

	// One player's two outcomes: the event and the rank a set win gives, and those a set loss gives.
	struct side
	{
		event win = event::none, loss = event::none;
		u32 win_rank = 0, loss_rank = 0;
		bool operator==(const side&) const = default;
	};
	using stakes = std::array<side, 2>; // left, right
	using score = std::array<u32, 2>;   // the games each side has won before this game, left and right

	// One side of rank_stakes: {"win":<event>,"winRank":<0..34>,"loss":<event>,"lossRank":<0..34>}, each event one of none,
	// promote, demote and place. The rule below reads only a promoting win and a demoting loss.
	std::optional<side> read_side(const json_value* value);

	// A placing player's count beside a side of rank_stakes. Display only: it is not part of the stakes word the PCs
	// agree on.
	struct placement
	{
		u32 done = 0, total = 0;
		bool operator==(const placement&) const = default;
	};

	// A placement count, {"done":0..total,"total":1..10}; none when it is left out, null or not a valid count (the notices then
	// show the rank).
	std::optional<placement> read_placement(const json_value* value);

	// The stakes one player plays a game under, from the set's score before that game.
	struct game_stake
	{
		bool promotion = false, demotion = false;
		bool operator==(const game_stake&) const = default;
	};

	game_stake at(const stakes& set, u32 player, const score& games, u32 first_to) noexcept;

	// Each side's stake word and promoted rank if it wins this game (-1 for no promotion).
	// Recorded with the game so spectators and replay viewers write the same values at the same points.
	struct game_values
	{
		std::array<u32, 2> stake{};
		std::array<int, 2> promote{-1, -1};
		bool operator==(const game_values&) const = default;
		bool any() const noexcept
		{
			return stake[0] || stake[1] || promote[0] >= 0 || promote[1] >= 0;
		}
	};

	// The word the game reads as a side's stake: 1 shows the promotion chance and 2 the demotion risk. The game draws nothing for
	// its "both" value (4), so a side with both shows its promotion chance.
	inline u32 stake_word(const game_stake& stake) noexcept
	{
		if (stake.promotion)
			return pbd::game_profile::stake_promotion;
		return stake.demotion ? pbd::game_profile::stake_demotion : pbd::game_profile::stake_none;
	}

	// The rank the rank-up screen names if `player` wins this game: only in a game whose win ends the set, when that
	// set win promotes the player or places them above rank 0.
	int promoted_rank(const stakes& set, u32 player, const score& games, u32 first_to) noexcept;

	game_values plan(const stakes& set, const score& games, u32 first_to) noexcept;

	// Viewers change values between games, outside the two loads around the VS screen and the battle, so setup and match end
	// use the recorded start.
	// Players instead take values from the game's command.
	inline constexpr bool values_may_change(u32 scene) noexcept
	{
		return scene != supported_game::scene::pre_vs_load && scene != supported_game::scene::pre_battle_load &&
		       !supported_game::battle_scene(scene);
	}

	// A write into the game's memory: a big-endian word or one byte.
	struct guest_write
	{
		u32 address = 0, bytes = 0, value = 0;
		bool operator==(const guest_write&) const = default;
	};
	struct write_plan
	{
		std::array<guest_write, 4> writes{};
		u32 count = 0;
		void add(u32 address, u32 bytes, u32 value) noexcept
		{
			assert(count < writes.size());
			if (count < writes.size())
				writes[count++] = {address, bytes, value};
		}
	};

	// Right after the battle's setup, which has just reset both stake words: both sides' stakes. Nothing when
	// neither side has one, so a game without stakes runs as the game left it.
	write_plan stake_writes(const game_values& game) noexcept;

	// The side the game recorded as the match's winner; none for a draw or anything else.
	std::optional<u32> winner_side(const std::array<u8, 3>& bytes) noexcept;

	// After the bookkeeping clears both change words, write a promoting winner's rank and change word. The other side's
	// rank is restored, so a corrected winner removes a wrong promotion.
	write_plan promotion_writes(const game_values& game, std::optional<u32> winner, const std::array<u32, 2>& held) noexcept;

	// Preserve a promotion across scene changes only after the guest's change word and rank byte confirm it.
	std::optional<u32> kept_promotion(const game_values& game, u32 player, u32 change_word, u8 rank_byte) noexcept;

	// The values as the players record them with a game, for a spectator's start and the replay's game start:
	// {"stakeLeft":0..2,"stakeRight":0..2,"promoteLeft":-1..34,"promoteRight":-1..34}.
	json_value values_json(const game_values& game);
	std::optional<game_values> read_values(const json_value* value);

	// Barrier announcements pack each side into 16 bits, left side low: win event in bits 0-1, loss event in 2-3,
	// win rank in 4-9 and loss rank in 10-15. Zero plans no stakes; a game uses only matching announcements.
	static_assert(static_cast<u32>(event::none) == 0 && static_cast<u32>(event::place) == 3, "an event fits two bits of a stakes word");
	u32 stakes_word(const stakes& set) noexcept;
	// The stakes in `word`; none for no stakes or a word stakes_word never writes.
	std::optional<stakes> read_stakes_word(u32 word) noexcept;
	// Both peers hold these words at the same barrier; use no stakes while their launcher updates disagree.
	inline std::optional<stakes> agreed_stakes(u32 own, u32 other) noexcept
	{
		return own == other ? read_stakes_word(own) : std::nullopt;
	}
} // namespace pbd::rank_stakes
