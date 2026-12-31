#pragma once

// The Ranked and Quick Match notices over a lobby set's screens. The owner thread composes one snapshot per fresh
// boundary and the overlays draw it; nothing here touches input or game state.

#include "Emu/PBD/core/display/pbd_control_bar.h"
#include "Emu/PBD/core/display/pbd_game_overlay_model.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pbd::set_notices
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	using plate = pbd::game_overlay::plate;

	// Where the set came from (the launcher's vs_cards mode): a lobby room, Quick Match or Ranked.
	enum class set_mode : std::uint8_t
	{
		lobby,
		quick,
		ranked
	};

	// The plate a side shows: a placement plate while placing in Ranked, else its rank. Quick Match and lobby rooms
	// never show placement.
	plate plate_for(set_mode mode, const std::optional<pbd::rank_stakes::placement>& placing, u32 rank) noexcept;

	// The game's screen at a boundary, from its scene and its pending fight phase. The knockout
	// is the K.O. and its slow motion, the HUD still up; the round's result is the replay, the win pose and the reload after.
	enum class screen : std::uint8_t
	{
		other,
		vs,
		character_intro,
		round_intro,
		fight,
		knockout,
		round_result
	};

	// No side: the intro's own side is not known (a reload between rounds, a frame between the two intros).
	inline constexpr std::uint32_t no_side = 2;

	struct side
	{
		std::string name;      // the set manifest's display name
		std::string character; // the VS caption (the fighter's name in capitals); empty when the launcher named none
		plate shown;
		bool operator==(const side&) const = default;
	};

	struct snapshot
	{
		u64 generation = 0; // the emulation that published it; another emulation draws nothing
		bool active = false;
		set_mode mode = set_mode::lobby;
		std::array<side, 2> sides{};
		u32 local = 0; // this PC's side: 0 left, 1 right
		u32 game_number = 0, first_to = 0;
		std::array<u32, 2> games{}; // the games each side has won before this game
		bool replay = false;        // a drawn game played again under its number
		// The set's stakes from the launcher (rank_stakes), for the stake words over the VS cards and between games.
		std::optional<pbd::rank_stakes::stakes> stakes;
		// The stake words the stock screens show in this game (the stock stake pill): 0 none, 1 promotion, 2 demotion.
		std::array<u32, 2> game_stakes{};
		// Whether the fight draws each side's plate.
		std::array<bool, 2> plate_drawn{};
		// Whether the game has written a side's change word at this knockout (its plate flips to the new rank).
		std::array<bool, 2> promoted{};
		screen now = screen::other;
		// The game's first character intro: no round of this game has been fought yet.
		bool first_intro = false;
		// Whose character intro plays (0 left, 1 right, no_side between them).
		u32 intro_side = no_side;
		bool operator==(const snapshot&) const = default;
	};

	// What the session knows when it composes: the manifest, the launcher's display commands and the game at this boundary.
	struct set_view
	{
		set_mode mode = set_mode::lobby;
		std::array<std::string_view, 2> names{}, characters{}; // Borrowed only until composition or publication.
		std::array<u32, 2> ranks{};
		std::array<std::optional<pbd::rank_stakes::placement>, 2> placements;
		u32 local = 0, game_number = 0, first_to = 0;
		std::array<u32, 2> games{};
		bool replay = false;
		std::optional<pbd::rank_stakes::stakes> stakes;
		std::array<u32, 2> game_stakes{};
		std::array<bool, 2> plate_drawn{};
		std::array<bool, 2> promoted{};
		screen now = screen::other;
		bool first_intro = false;
		u32 intro_side = no_side;
		bool rank_profiles = false;
	};

	inline void sample_placements(set_view& set, auto read_plates, auto promoted)
	{
		if (set.mode != set_mode::ranked || (set.now != screen::round_intro && set.now != screen::fight && set.now != screen::knockout))
			return;
		bool sampled = false;
		for (u32 side = 0; side < 2; ++side)
		{
			if (!set.placements[side] || !set.placements[side]->total)
				continue;
			if (!sampled)
			{
				read_plates();
				sampled = true;
			}
			if (set.now == screen::knockout)
				set.promoted[side] = promoted(side);
		}
	}

	snapshot compose(const set_view& set);

	// The scene and pending phase as a screen: the VS screen, or a battle scene with the pending phase naming intro,
	// round call, fight, knockout and replay.
	inline constexpr screen screen_of(u32 scene, u32 pending) noexcept
	{
		if (scene == supported_game::scene::vs_screen)
			return screen::vs;
		if (!supported_game::battle_scene(scene))
			return screen::other;
		if (pending <= 3)
			return screen::character_intro;
		if (pending == 4)
			return screen::round_intro;
		if (pending == 5)
			return screen::fight;
		if (pending >= 6 && pending <= 8)
			return screen::knockout;
		return (pending >= 9 && pending <= 12) || pending == 37 ? screen::round_result : screen::other;
	}

	// Whose character intro the pending phase plays: 1 the left fighter, 2 the right; any other phase none.
	inline constexpr u32 intro_side_of(u32 scene, u32 pending) noexcept
	{
		if (!supported_game::battle_scene(scene))
			return no_side;
		return pending == 1 ? 0u : pending == 2 ? 1u :
		                                          no_side;
	}

	// The Placement Match pill on a placing player's own intro, unless the game draws its own stake pill there.
	bool intro_pill(const snapshot& set) noexcept;

	// The placement plate over the game's rank 0 plate while a placing Ranked side's HUD is up, until the knockout
	// writes its change word.
	bool life_plate(const snapshot& set, u32 player) noexcept;

	// The stake word on the VS screen and between games, for the game that can end the set that way.
	enum class stake_word : std::uint8_t
	{
		none,
		promotion,
		demotion
	};
	// A player with both shows the promotion chance, as the game does.
	stake_word word_for(const pbd::rank_stakes::game_stake& stake) noexcept;
	stake_word stake_for(const snapshot& set, u32 player, const std::array<u32, 2>& games) noexcept;
	inline std::string_view stake_words(stake_word word) noexcept
	{
		return word == stake_word::promotion ? "Promotion Chance" : word == stake_word::demotion ? "Demotion Risk" :
		                                                                                           "";
	}

	// The notices' words.
	std::string upper(std::string_view text);

	// The cover's tag over its headline: RANKED or QUICK MATCH; nothing in a lobby room.
	inline std::string_view mode_tag(set_mode mode) noexcept
	{
		return mode == set_mode::ranked ? "RANKED" : mode == set_mode::quick ? "QUICK MATCH" :
		                                                                       "";
	}
	inline std::string game_headline(u32 game_number)
	{
		return "GAME " + std::to_string(game_number);
	}
	inline std::string first_to_caption(u32 first_to)
	{
		return "FIRST TO " + std::to_string(first_to);
	}
	// The cover's caption at the bottom: FIRST TO n, or DRAW · PLAYED AGAIN for a drawn game's replay; GAME n · FIRST TO n when a
	// wait takes the headline's place.
	std::string cover_caption(const snapshot& set, bool waiting);

	// A placement plate's words: "Placing 2/5".
	inline std::string placing_words(u32 done, u32 total)
	{
		return "Placing " + std::to_string(done) + "/" + std::to_string(total);
	}
	// What is left of placement under Set complete's big plate: "2 sets to go", "1 set to go", or "1 more set" for a character
	// at its total that is still not placed.
	std::string sets_to_go(u32 done, u32 total);

	inline bool opponent_result_shown(const pbd::game_overlay::snapshot& panel) noexcept
	{
		return panel.kind == pbd::game_overlay::panel_kind::post_set && (panel.you == 'L' || panel.you == 'R') &&
		       panel.opponent.shown.shown != plate::kind::none;
	}

	std::string opponent_caption(const pbd::game_overlay::opponent_result& result);

	// Set complete's headline (one per state): RANK UP or RANK ATTAINED for a settled rank change, else the panel's own title
	// (YOU WIN, YOU LOSE, NO CONTEST, FORFEITED ...).
	std::string headline(const pbd::game_overlay::snapshot& panel);
	// The caption under the set's score: SET COMPLETE after the set, FIRST TO n between games.
	std::string score_caption(const pbd::game_overlay::snapshot& panel);
	// The other player's status at the opposite edge: rival=, or an older launcher's countdown detail.
	std::string_view rival_line(const pbd::game_overlay::snapshot& panel) noexcept;
	// The row whose label carries the countdown's seconds: countdown_row=, or the first row with an older launcher's timer=.
	std::optional<u32> countdown_row(const pbd::game_overlay::snapshot& panel) noexcept;
	// "MMR 1216", with the change after a promotion or a set that left the rank ("+13", "−14"); no change for the set that placed
	// the player, whose rating meant little until then.
	inline std::string rating_caption(const pbd::game_overlay::rank_result& rank)
	{
		return "MMR " + std::to_string(rank.rating);
	}
	std::string rating_change(const pbd::game_overlay::rank_result& rank);

	// A connection's 0..4 bars as the notices colour them: green at 4, amber at 2..3, red below.
	enum class signal : std::uint8_t
	{
		good,
		fair,
		poor
	};
	inline constexpr signal signal_of(u32 bars) noexcept
	{
		return bars >= 4 ? signal::good : bars >= 2 ? signal::fair :
		                                              signal::poor;
	}

	// The search line under the dummy's life bar while the launcher searches during Practice, after its turning icon and
	// SEARCHING: "Ranked · Placing " and the count (drawn in gold), or "Ranked", or "Quick Match".
	struct search_line
	{
		std::string mode, count;
		bool operator==(const search_line&) const = default;
	};
	search_line search_words(bool ranked, std::optional<std::pair<u32, u32>> placing);

	// The connection on the in-game controls page of a two-PC set: the route and the frames live there, not over the fight.
	std::string connection_words(u32 delay, u32 rollback, bool relayed);

	// Whether the connection line over the game draws. In the current set it shows only while a round is fought, over
	// the round call and the fight. The compact line holds only the delays: through a fight it shows the local delay
	// alone, and elsewhere it waits for a second value, the opponent's delay or a queued change.
	inline constexpr bool connection_shown(bool current_set, screen now, bool compact, bool second_value) noexcept
	{
		const bool fighting = current_set && now == screen::fight;
		if (current_set && now != screen::round_intro && !fighting)
			return false;
		return !compact || fighting || second_value;
	}

	// The leave chord's line while it is held: a Ranked set says the hold forfeits it; then "Leaving".
	std::string leave_words(set_mode mode, bool set_complete, bool done);

	// Set complete's counter flip, on the frame the game already holds once the rating arrives: the next lamp lights with
	// its flash, the number flips, then what is left fades in. Milliseconds from the moment the rated panel first showed.
	inline constexpr u64 flip_lamp_ms = 250, flip_number_ms = 600, flip_settle_ms = 1000;
	struct flip_look
	{
		u32 lamps = 0;      // lamps lit
		bool flash = false; // the newest lamp carries the flash
		u32 count = 0;      // the number on the plate
		float to_go = 0.f;  // what is left, 0..1 opacity
	};
	flip_look flip_at(const pbd::game_overlay::placing& placement, u64 elapsed_ms) noexcept;
	// Which look a launcher panel takes.
	enum class panel_look : std::uint8_t
	{
		cover,
		question,
		placement,
		rank_headline,
		rank_line,
		result,
		between,
		prompt
	};
	panel_look look_of(const pbd::game_overlay::snapshot& panel) noexcept;
	// How far the held game dims under each look.
	inline constexpr float held_shade(panel_look look, bool scored) noexcept
	{
		if (look == panel_look::rank_headline)
			return .55f;
		if (!scored)
			return .45f;
		switch (look)
		{
		case panel_look::between: return .28f;
		case panel_look::question:
		case panel_look::result:
		case panel_look::rank_line: return .34f;
		default: return .3f;
		}
	}

	// Your own plate under your name band steps aside when Set complete shows your plate itself (the big plate, a rank headline
	// or a rank line), so it is never shown twice.
	inline bool own_plate_aside(panel_look look) noexcept
	{
		return look == panel_look::placement || look == panel_look::rank_headline || look == panel_look::rank_line;
	}
	// The prompts along the foot, only for keys that act now: Move with two or more open rows, then the panel's confirm and back.
	std::vector<pbd::control_bar::prompt> prompts(const pbd::game_overlay::snapshot& panel);

	// The flip plays once per panel command and count, however often the panel is republished.
	u64 flip_key(const pbd::game_overlay::snapshot& panel) noexcept;

	// Once the lobby ends the set the picture fades to black while the launcher takes over; the fade adds no time.
	inline constexpr u64 handoff_fade_ms = 300;

	// The lobby's session writes the hand-off and the notices on the owner thread; the overlay reads both on the render
	// thread.
	void hand_off(u64 generation, u64 now_ms) noexcept;
	// The black over the picture, 0..1, `elapsed_ms` after the hand-off.
	inline constexpr float handoff_fade(u64 elapsed_ms) noexcept
	{
		return elapsed_ms >= handoff_fade_ms ? 1.f : static_cast<float>(elapsed_ms) / static_cast<float>(handoff_fade_ms);
	}
	// The black for this emulation at `now_ms` (the clock hand_off was given); 0 before any hand-off.
	float handoff_shade(u64 generation, u64 now_ms) noexcept;

	void publish(u64 generation, snapshot value);
	std::array<plate, 2> plates(u64 generation);
	// Returns true when a new owning snapshot was needed.
	bool publish_view(u64 generation, const set_view& set);
	u64 revision();
	snapshot load();
} // namespace pbd::set_notices
