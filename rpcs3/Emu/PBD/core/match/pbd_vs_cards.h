#pragma once

#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

// The VS cards over the stock VS screen in a lobby set: score, length and stake words, and each player's card over a
// watcher's cover. Composed per boundary and only drawn by the overlay; nothing here touches input or game state.
namespace pbd::vs_cards
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	using plate = pbd::game_overlay::plate;
	using stake_word = pbd::set_notices::stake_word;

	// The VS screen is scene 10; the select and fights never show a card.
	inline constexpr bool vs_scene(u32 scene)
	{
		return scene == 10;
	}

	struct card
	{
		std::string name;      // the set manifest's display name
		std::string character; // the fighter's caption (its name in capitals); empty when the launcher named none
		plate shown;
		stake_word stake = stake_word::none;
		bool operator==(const card&) const = default;
	};

	struct snapshot
	{
		u64 generation = 0; // the emulation that published it; another emulation draws nothing
		bool visible = false;
		std::array<card, 2> cards{}; // left, right
		u32 local = 0;               // this PC's card: 0 left, 1 right
		// The set's score before this game, when the composer knows it (a watcher does not), and its length.
		std::optional<std::array<u32, 2>> games;
		u32 first_to = 0;
		bool over_cover = false; // drawn over a cover that hides the game's VS screen (a watcher's), not over the screen itself
		bool operator==(const snapshot&) const = default;
	};

	struct set_view
	{
		std::array<std::string, 2> names, characters;
		std::array<plate, 2> plates{};
		u32 local = 0, game_number = 0, first_to = 0;
		std::optional<pbd::rank_stakes::score> games;
		std::optional<pbd::rank_stakes::stakes> stakes;
		// A watcher's cover hides the game's VS screen, so its cards carry the names and plates; over the stock VS screen
		// the game's portraits already show them.
		bool over_cover = false;
	};

	// The spectator overlay covers both a launched watcher and an adopted held game while its verified picture is hidden.
	// Cards over that cover carry the names; a visible watch uses the stock VS portraits behind the cards.
	inline constexpr bool watch_over_cover(bool cover_overlay, bool watch_visible)
	{
		return cover_overlay && !watch_visible;
	}

	// The stake word over one player's card in this game: none before the game that can end the set; a
	// player with both shows the promotion chance, as the game does.
	inline stake_word stake_of(const set_view& set, u32 player)
	{
		if (!set.stakes || !set.games)
			return stake_word::none;
		const auto stake = pbd::rank_stakes::at(*set.stakes, player, *set.games, set.first_to);
		return stake.promotion ? stake_word::promotion : stake.demotion ? stake_word::demotion :
		                                                                  stake_word::none;
	}

	// The cards for one fresh boundary: shown while the game is on a VS screen, hidden on every other scene.
	inline snapshot compose(const set_view& set, u32 scene)
	{
		snapshot out;
		if (!vs_scene(scene) || set.local > 1 || !set.game_number)
			return out;
		for (u32 side = 0; side < 2; side++)
			out.cards[side] = {set.names[side], set.characters[side], set.plates[side], stake_of(set, side)};
		out.visible = true;
		out.local = set.local;
		out.games = set.games;
		out.first_to = set.first_to;
		out.over_cover = set.over_cover;
		return out;
	}

	// The session publishes the cards on the owner thread; the overlay reads them on the render thread and rebuilds its draw
	// list only when a published value or generation changes.
	struct publication
	{
		std::mutex mutex;
		snapshot value;
		std::atomic<u64> revision{0};
	};
	namespace detail
	{
		inline publication published;
	}

	inline void publish(u64 generation, snapshot value)
	{
		value.generation = generation;
		std::lock_guard lock(detail::published.mutex);
		if (detail::published.value == value)
			return;
		detail::published.value = std::move(value);
		detail::published.revision.fetch_add(1, std::memory_order_release);
	}
	inline void hide(u64 generation)
	{
		publish(generation, snapshot{});
	}
	inline u64 revision()
	{
		return detail::published.revision.load(std::memory_order_acquire);
	}
	inline snapshot load()
	{
		std::lock_guard lock(detail::published.mutex);
		return detail::published.value;
	}
} // namespace pbd::vs_cards
