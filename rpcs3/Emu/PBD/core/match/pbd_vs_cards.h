#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// The VS cards over the stock VS screen in a lobby set: score, length and stake words, and each player's card over a
// watcher's cover. Composed per boundary and only drawn by the overlay; nothing here touches input or game state.
namespace pbd::vs_cards
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	using plate = pbd::game_overlay::plate;
	using stake_word = pbd::set_notices::stake_word;

	// Only the VS screen shows a card; the select and fights never do.
	inline constexpr bool vs_scene(u32 scene)
	{
		return scene == supported_game::scene::vs_screen;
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
		std::array<std::string_view, 2> names{}, characters{};
		std::array<plate, 2> plates{};
		u32 local = 0, game_number = 0, first_to = 0;
		std::optional<pbd::rank_stakes::score> games;
		std::optional<pbd::rank_stakes::stakes> stakes;
		// A watcher's cover hides the game's VS screen, so its cards carry the names and plates; over the stock VS screen
		// the game's portraits already show them.
		bool over_cover = false;
	};

	// While the spectator overlay's cover hides the game, the cards on it carry the names; over the game's own VS screen its
	// portraits show them.
	inline constexpr bool watch_over_cover(bool cover_overlay, bool watch_visible)
	{
		return cover_overlay && !watch_visible;
	}

	// The cards for one fresh boundary: shown while the game is on a VS screen, hidden on every other scene.
	snapshot compose(const set_view& set, u32 scene);

	// The session publishes the cards on the owner thread; the overlay reads them on the render thread.
	bool publish_view(u64 generation, const set_view& set, u32 scene) noexcept;
	void publish(u64 generation, snapshot value);
	void hide(u64 generation);
	u64 revision();
	snapshot load();
} // namespace pbd::vs_cards
