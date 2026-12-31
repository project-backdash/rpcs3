#pragma once

#include "Emu/PBD/core/match/pbd_select_timer.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The session's per-frame update composes the selection countdown band from the native view at each fresh local sample; the RSX only draws it.
// Both peers use the same boundary and view, while pbd::select_timer alone controls the input at zero.
namespace pbd::select_band
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;

	// The stage picker's controls in the stock stage select; {cross} draws as the pad's Cross glyph.
	inline constexpr std::string_view picker_hint = "{cross} stops the roulette \xC2\xB7 Up opens the stage list \xC2\xB7 at zero it stops by itself";
	inline constexpr std::string_view right_side_rule = "Right side picks";
	// A game the lobby started with a random stage (the loser's Rematch with random stage): the stage countdown starts at zero, so
	// the roulette stops by itself for both players and nobody picks.
	inline constexpr std::string_view random_stage_title = "Random stage";
	inline constexpr std::string_view random_stage_detail = "The roulette stops by itself";
	// A game the loser started with Change character: only the loser picks a fighter, the winner keeps theirs, and the last game's
	// stage is taken again for both players.
	inline constexpr std::string_view kept_fighter_title = "Your fighter stays";
	inline constexpr std::string_view same_stage_title = "Same stage";
	inline constexpr std::string_view same_stage_detail = "The last game's stage stays";
	inline constexpr std::string_view unnamed_opponent = "Your opponent";
	inline constexpr std::size_t name_limit = 16;

	// The opponent's name as the band writes it: printable ASCII, trimmed, at most name_limit characters; "Your
	// opponent" when empty.
	std::string display_name(std::string_view raw);

	struct snapshot
	{
		u64 generation = 0; // the emulation that published it; another emulation draws nothing
		bool visible = false;
		std::string title;           // "Choose your fighter", "Pick the stage", "<opponent> picks the stage", "Random stage",
		                             // "Your fighter stays" or "Same stage"
		u32 seconds = 0;             // whole seconds left in the countdown
		u32 frames = 0, total = 0;   // boundaries left and the countdown's length: the draining bar under the band
		std::string detail;          // "<opponent> is choosing" / "<opponent> is ready", the other player's fighter, or the stage rule
		bool detail_waiting = false; // the opponent is still choosing: drawn in the secondary ink
		std::string hint;            // the stage picker's controls with glyph tokens; empty for everyone else
		bool operator==(const snapshot&) const = default;
	};

	// The band for one sample: shown while a countdown runs in the VS select, hidden everywhere else.
	snapshot compose(const pbd::select_timer::band& countdown, const pbd::select_timer::view& now, u32 local_role, std::string_view opponent);

	// The session publishes the band on the owner thread; the overlay reads it on the render thread.
	bool publish_view(u64 generation, const pbd::select_timer::band& countdown, const pbd::select_timer::view& now, u32 local_role,
		std::string_view opponent) noexcept;
	void publish(u64 generation, snapshot value);
	void hide(u64 generation);
	u64 revision();
	snapshot load();
} // namespace pbd::select_band
