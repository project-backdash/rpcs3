#pragma once

#include "Emu/PBD/core/rollback/pbd_checkpoint_compatibility.h"

#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/core/match/pbd_set_channel.h"
#include "Emu/PBD/core/match/pbd_sync_facts.h"
#include "Emu/PBD/core/replay/pbd_match_recording.h"
#include "Emu/PBD/core/session/pbd_fight_timing.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>

// A lobby game's result follows from the game's own phases by the same rules as a replay's (pbd_match_recording.h). A
// frame counts only once both players' inputs for it are confirmed, so a predicted knockout, a disconnect or a slow PC
// can never become a result.
namespace pbd::lobby_set
{
	using namespace pbd::set_channel;
	// The launcher sends show_post_set once the lobby has both players' results of the set's last game. That this PC has
	// finished says nothing about whether the other one received its last inputs.
	inline bool terminal_results_acknowledged(bool complete, bool terminal, command_kind applied) noexcept
	{
		return complete && terminal && applied == command_kind::show_post_set;
	}
	using u32 = std::uint32_t;
	// Confirmed inputs go to the launcher in short batches, so spectators get them soon even from a slow PC.
	inline constexpr u32 confirmed_chunk_frames = 15;
	// Mix the character ban in force into the existing full-width options agreement; no new peer message or mask.
	inline constexpr u32 start_policy_digest(u32 options, bool ban_jinpachi)
	{
		fnv1a32 digest(options);
		digest.add_word(0); // Once the keyed draws switch, a rule that is gone. Both PCs of a match take this step alike.
		if (ban_jinpachi)
			digest.add_word(character_rule::ban_word);
		return digest.value();
	}
	inline constexpr const char* start_policy_refusal = "The other player uses a different game setting (match options).";
	// Both life bars start full in every lobby game: the applied handicap percents (left, right) must be this.
	using pbd::rematch::full_handicap;
	struct context
	{
		u32 stage = 0, left_row = 0, right_row = 0, rounds = 0;
		bool verified = false;
		u32 pending_phase = 0, round_ordinal = 0;
		std::array<std::uint16_t, 2> round_random{};
		bool round_verified = false;
		// The applied handicap percents, left and right, read with the picks (verified covers them).
		std::array<u32, 2> handicap{};
		u32 time_index = 0;
	};
	// Where a spectate of a game can start.
	enum class stream_start : std::uint8_t
	{
		any_intro,     // whichever intro comes first; no round call is checked
		round_call,    // the round call, whose random words a watcher's game needs
		from_selection // as round_call, and the stream is published from the select on (game_preparing)
	};
	struct clean_start
	{
		u32 seed = 0;
		std::uint64_t generation = 0;
		std::string recipe_sha256, title_id;
		bool verified = false;
		std::string checkpoint_sha256{};
		u32 counter = 0;
		bool natural = false;
		bool start_skip = false, exit_gate = false, phase_delay = false;
		bool ban_jinpachi = false, direct_start = false;
		u32 battle_clock_version = 0, menu_hash_mask = 0;
		// The throw break rule the games run with once the agreed delay is applied.
		pbd::throw_break::lookahead_setting throw_break{};
		stream_start stream = stream_start::any_intro;
	};
	struct input_records
	{
		std::array<std::uint16_t, 2> raw{}, applied{};
		bool verified = false;
		std::array<u32, 2> look_slots{};
	};
	// The end is an exclusive native update boundary, while final_frame counts only executed digital samples.
	struct sealed_game_result
	{
		u32 game_number = 0, end_boundary = 0, final_frame = 0;
		score games; // the set's, with this game
		pbd::match_recording::winner outcome = pbd::match_recording::winner::none;
		bool terminal = false; // the game that ended the set
		// The rows the fighters played (left, right), as the game's result reported them.
		std::array<u32, 2> rows{};
	};
	// Confirmed input buffered before a game's game_started, in frames; the select countdowns bound it, so this only
	// catches a selection that never ends.
	inline constexpr std::size_t presentation_frames = 9000;
	// A fixed set keeps the automatic pre-selection's bound (its own selection times out after 3,600 samples).
	inline constexpr std::size_t fixed_presentation_frames = 4096;
	// Around the two countdowns: the previous game's exit, the zero presses' cadence, the VS load and the character intro.
	inline constexpr std::size_t presentation_margin_frames = 3600;
	// The bound for one set. The manifest admits countdowns up to 99 s each (11,880 frames together), so an in-game set whose
	// countdowns need more than presentation_frames gets their length plus the margin; the default 30 s and 15 s keep 9000.
	inline std::size_t presentation_limit(const manifest& m)
	{
		if (!in_game(m))
			return fixed_presentation_frames;
		const std::size_t countdowns = (std::size_t{m.selection.character_seconds} + m.selection.stage_seconds) * 60;
		return std::max(presentation_frames, countdowns + presentation_margin_frames);
	}
	inline std::array<std::uint8_t, 8> pad_record(std::uint16_t buttons)
	{
		return {static_cast<std::uint8_t>(buttons), static_cast<std::uint8_t>(buttons >> 8), 0, 0, 0, 0, 0, 0};
	}
} // namespace pbd::lobby_set
