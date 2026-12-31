#pragma once

#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_types.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/emulator/replay/pbd_replay_restore.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::replay_start
{
	struct capsule_start
	{
		std::uint32_t left = 0, right = 0, stage = 0, prior = 0, mob_batches = 0, counter = 0;
		std::uint32_t ordinal = 0, pre_ordinal = 0, input_counter = 0;
		bool allow_jinpachi = true, input_context = false;
		std::array<std::uint32_t, 2> handicaps{};
		std::array<std::uint32_t, 2> ranks{};
		// The PLAYER DATA numbers each bar showed (players[i] "wins" and "losses"); zeros when a start names none.
		std::array<pbd::game_profile::record, 2> records{};
		pbd::custom_wire::pair looks;
		std::array<std::uint8_t, 13> options{};
		std::array<std::uint8_t, 1> rounds_option{};
		std::array<std::uint8_t, 44> rules{};
		replay_carry::game_values carry;
		std::optional<replay_notices::placements> placements;
		// The throw break rule as the game started with it; none in a recording without the rule.
		pbd::throw_break::lookahead_setting throw_break;
		std::unique_ptr<replay_restore::generators> before_styles, before_match;
	};

	// One player of a game start capsule as the recorder writes it.
	pbd::json::json_value capsule_player(std::string id, std::string name, std::uint32_t fighter, std::uint32_t costume,
		std::uint32_t row, std::uint32_t rank, const std::optional<pbd::game_profile::record>& shown,
		const std::optional<pbd::custom_wire::drawn>& look = std::nullopt);

	// The JSON of a game_start.capsule. The caller authenticates its transport identity.
	pbd::json::result<pbd::json::json_value> parse_capsule(std::string_view text);
	enum class source
	{
		external,
		saved_game
	};
	// Both sources require the same native start. Only saved games use the optional placement overlay.
	pbd::json::result<capsule_start> read_capsule_start(const pbd::json::json_value& cap, std::uint32_t seed,
		source from = source::external) noexcept;
} // namespace pbd::replay_start
