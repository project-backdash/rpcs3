#pragma once

#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/match/pbd_rematch_json.h"
#include "Emu/PBD/core/match/pbd_set_manifest.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::set_channel
{
	enum class command_kind
	{
		continue_game,
		show_post_set,
		choice_rejected,
		end_set,
		chat_overlay,
		stream_status,
		vs_cards,
		next_set,
		rank_stakes
	};
	// vs_cards' optional "mode": the matchmaking the set came from, for the notices' wording; none in a lobby room.
	enum class card_mode : std::uint8_t
	{
		none,
		quick,
		ranked
	};
	struct command
	{
		command_kind kind = command_kind::end_set;
		std::uint64_t serial = 0;
		std::uint32_t game_number = 0;
		score games;
		// continue_game only: the drawn game is played again under its own number ("replay":"draw").
		bool replay = false;
		// continue_game only: the last game's loser chose Rematch with a random stage, so the stage countdown starts at
		// zero.
		bool random_stage = false;
		std::optional<pbd::rematch::load> rematch;
		bool visible = false;
		std::string reason, status;
		// chat_overlay only: the messages to add.
		std::vector<pbd::corner_chat::message> additions;
		// vs_cards only: the optional mode and fighter captions (left, right), upper case, printable ASCII.
		card_mode mode = card_mode::none;
		std::array<std::string, 2> characters;
		// next_set only: the new set's identity and length (game_number is 1 and games 0-0), and each player's rank for it when
		// the command names one (left, right).
		std::string next_set_id, next_match_id;
		std::uint32_t first_to_games = 0;
		std::array<std::optional<std::uint32_t>, 2> ranks;
		std::array<std::optional<std::vector<rank_group>>, 2> rank_tables;
		// rank_stakes only: what a set win and a set loss give each player (left, right), and each placing player's count.
		pbd::rank_stakes::stakes stakes{};
		std::array<std::optional<pbd::rank_stakes::placement>, 2> placements;
		// rank_stakes and next_set: each player's PLAYER DATA record from before the set the command names, when it names a valid
		// one (left, right); next_set names a table instead for a player who picks in the game's select. Display only.
		std::array<std::optional<game_record>, 2> records;
		std::array<std::optional<std::vector<record_group>>, 2> record_tables;
		// Display-only optional fields that were present but invalid, by name ("vs_cards.mode"): read as left out, never a
		// refusal, since a refused display command would end the set. The session logs them.
		std::vector<std::string> ignored;
		// chat_overlay, stream_status, vs_cards and rank_stakes only: why the content cannot be used. Nothing of such a command
		// is read; it is acknowledged, and what was shown last stays.
		std::string unusable;
	};

	// The command in `text`, or why it is refused. `expected` is the set as it stands: what a command repeats from it must be
	// unchanged. The command must carry `serial` and, to continue, follow `current_game`.
	result<command> parse_command(std::string_view text, const manifest& expected, std::uint64_t serial, std::uint32_t current_game);
} // namespace pbd::set_channel
