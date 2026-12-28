#include "Emu/PBD/core/match/pbd_rank_stakes.h"

namespace pbd::rank_stakes
{
	namespace
	{
		std::optional<event> read_event(const json_value* value)
		{
			if (!value || value->kind != pbd::json::json_kind::string)
				return {};
			const auto& text = value->text;
			if (text == "none")
				return event::none;
			if (text == "promote")
				return event::promote;
			if (text == "demote")
				return event::demote;
			if (text == "place")
				return event::place;
			return {};
		}
	} // namespace

	std::optional<side> read_side(const json_value* value)
	{
		side out;
		const auto win = read_event(value ? value->find("win") : nullptr);
		const auto loss = read_event(value ? value->find("loss") : nullptr);
		if (!win || !loss || !pbd::json::number32(value->find("winRank"), 0, pbd::game_profile::top_rank, out.win_rank) ||
			!pbd::json::number32(value->find("lossRank"), 0, pbd::game_profile::top_rank, out.loss_rank))
			return {};
		out.win = *win;
		out.loss = *loss;
		return out;
	}

	std::optional<placement> read_placement(const json_value* value)
	{
		placement out;
		if (!value || value->kind != pbd::json::json_kind::object ||
			!pbd::json::number32(value->find("total"), 1, pbd::game_profile::max_placement_sets, out.total) ||
			!pbd::json::number32(value->find("done"), 0, out.total, out.done))
			return {};
		return out;
	}

	game_stake at(const stakes& set, u32 player, const score& games, u32 first_to) noexcept
	{
		game_stake out;
		if (player > 1 || !first_to)
			return out;
		const auto& own = set[player];
		out.promotion = games[player] == first_to - 1 && own.win == event::promote;
		out.demotion = games[player ^ 1] == first_to - 1 && own.loss == event::demote;
		return out;
	}

	int promoted_rank(const stakes& set, u32 player, const score& games, u32 first_to) noexcept
	{
		if (player > 1 || !first_to || games[player] != first_to - 1)
			return -1;
		const auto& own = set[player];
		const bool shown = own.win == event::promote || (own.win == event::place && own.win_rank > 0);
		return shown ? static_cast<int>(own.win_rank) : -1;
	}

	game_values plan(const stakes& set, const score& games, u32 first_to) noexcept
	{
		game_values out;
		for (u32 player = 0; player < 2; ++player)
		{
			out.stake[player] = stake_word(at(set, player, games, first_to));
			out.promote[player] = promoted_rank(set, player, games, first_to);
		}
		return out;
	}

	write_plan stake_writes(const game_values& game) noexcept
	{
		write_plan out;
		if (game.stake[0] || game.stake[1])
			for (u32 side = 0; side < 2; ++side)
				out.add(pbd::game_profile::stake_address(side), 4, game.stake[side]);
		return out;
	}

	std::optional<u32> winner_side(const std::array<u8, 3>& bytes) noexcept
	{
		if (bytes == std::array<u8, 3>{1, 0, 1})
			return 0u;
		if (bytes == std::array<u8, 3>{2, 1, 0})
			return 1u;
		return std::nullopt;
	}

	write_plan promotion_writes(const game_values& game, std::optional<u32> winner, const std::array<u32, 2>& held) noexcept
	{
		write_plan out;
		if (game.promote[0] < 0 && game.promote[1] < 0)
			return out;
		const bool promoted = winner && *winner < 2 && game.promote[*winner] >= 0;
		for (u32 side = 0; side < 2; ++side)
		{
			if (promoted && side == *winner)
				out.add(pbd::game_profile::rank_address(side), 1, static_cast<u32>(game.promote[side]));
			else
				out.add(pbd::game_profile::rank_address(side), 1, pbd::game_profile::rank_byte(held[side]));
		}
		if (promoted)
			out.add(pbd::game_profile::change_address(*winner), 4, pbd::game_profile::change_promoted);
		return out;
	}

	std::optional<u32> kept_promotion(const game_values& game, u32 player, u32 change_word, u8 rank_byte) noexcept
	{
		if (player > 1 || game.promote[player] < 0 || change_word != pbd::game_profile::change_promoted ||
			rank_byte != static_cast<u8>(game.promote[player]))
			return std::nullopt;
		return static_cast<u32>(game.promote[player]);
	}

	json_value values_json(const game_values& game)
	{
		const auto rank = [](int value)
		{
			auto out = json_value::number(0);
			out.text = std::to_string(value);
			return out;
		};
		return json_value::object({{"stakeLeft", json_value::number(game.stake[0])}, {"stakeRight", json_value::number(game.stake[1])},
			{"promoteLeft", rank(game.promote[0])}, {"promoteRight", rank(game.promote[1])}});
	}

	std::optional<game_values> read_values(const json_value* value)
	{
		game_values out;
		if (!value || value->kind != pbd::json::json_kind::object)
			return {};
		const std::array<std::string_view, 2> stakes{"stakeLeft", "stakeRight"}, promotions{"promoteLeft", "promoteRight"};
		for (u32 side = 0; side < 2; ++side)
		{
			const auto* promote = value->find(promotions[side]);
			u32 rank = 0;
			if (!pbd::json::number32(value->find(stakes[side]), 0, pbd::game_profile::stake_demotion, out.stake[side]) || !promote)
				return {};
			if (promote->kind == pbd::json::json_kind::number && promote->text == "-1")
				out.promote[side] = -1;
			else if (pbd::json::number32(promote, 0, pbd::game_profile::top_rank, rank))
				out.promote[side] = static_cast<int>(rank);
			else
				return {};
		}
		return out;
	}

	u32 stakes_word(const stakes& set) noexcept
	{
		u32 word = 0;
		for (u32 player = 0; player < 2; ++player)
		{
			const auto& own = set[player];
			const u32 half = static_cast<u32>(own.win) | static_cast<u32>(own.loss) << 2 | (own.win_rank & 63u) << 4 | (own.loss_rank & 63u) << 10;
			word |= half << (16 * player);
		}
		return word;
	}

	std::optional<stakes> read_stakes_word(u32 word) noexcept
	{
		if (!word)
			return {};
		stakes out;
		for (u32 player = 0; player < 2; ++player)
		{
			const u32 half = word >> (16 * player) & 0xffffu;
			auto& own = out[player];
			own.win = static_cast<event>(half & 3u);
			own.loss = static_cast<event>(half >> 2 & 3u);
			own.win_rank = half >> 4 & 63u;
			own.loss_rank = half >> 10 & 63u;
			if (own.win_rank > pbd::game_profile::top_rank || own.loss_rank > pbd::game_profile::top_rank)
				return {};
		}
		return out;
	}
} // namespace pbd::rank_stakes
