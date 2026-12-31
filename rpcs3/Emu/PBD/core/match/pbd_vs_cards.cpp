#include "Emu/PBD/core/match/pbd_vs_cards.h"
#include "Emu/PBD/core/match/pbd_drawn_value.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

namespace pbd::vs_cards
{
	namespace
	{
		// The stake word over one player's card in this game: none before the game that can end the set.
		stake_word stake_of(const set_view& set, u32 player)
		{
			if (!set.stakes || !set.games)
				return stake_word::none;
			return pbd::set_notices::word_for(pbd::rank_stakes::at(*set.stakes, player, *set.games, set.first_to));
		}

		drawn_value<snapshot> published;
	} // namespace

	snapshot compose(const set_view& set, u32 scene)
	{
		snapshot out;
		if (!vs_scene(scene) || set.local > 1 || !set.game_number)
			return out;
		for (u32 side = 0; side < 2; side++)
			out.cards[side] = {std::string(set.names[side]), std::string(set.characters[side]), set.plates[side], stake_of(set, side)};
		out.visible = true;
		out.local = set.local;
		out.games = set.games;
		out.first_to = set.first_to;
		out.over_cover = set.over_cover;
		return out;
	}

	bool publish_view(u64 generation, const set_view& set, u32 scene) noexcept
	{
		return pbd::try_optional([&] { publish(generation, compose(set, scene)); });
	}

	void publish(u64 generation, snapshot value)
	{
		published.publish(generation, std::move(value));
	}
	void hide(u64 generation)
	{
		publish(generation, {});
	}
	u64 revision()
	{
		return published.revision();
	}
	snapshot load()
	{
		return published.load();
	}
} // namespace pbd::vs_cards
