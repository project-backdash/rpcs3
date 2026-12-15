#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_types.h"
#include <array>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd
{
	struct input_command_model
	{
		struct field_def
		{
			const char* name;
			u32 addr;
			u8 width;
		};
		// Menu/scene fields.
		static constexpr std::array<field_def, 17> known_fields{{{"frame", game_address::pad_frame, 4}, {"scene_timer", game_address::scene_timer, 4}, {"mode", pbd::supported_game::game_mode_address, 4}, {"rounds_source", game_address::rounds_option, 1},
			{"handicap_p1", game_address::handicaps[0], 2}, {"handicap_p2", game_address::handicaps[1], 2}, {"mode_req", game_address::scene_request, 4},
			{"scene", pbd::supported_game::scene_address, 4},
			{"subscene", pbd::supported_game::subscene_address, 4}, {"title_last", game_address::title_last_choice, 1}, {"title_cursor", game_address::title_cursor, 4},
			{"pref_difficulty", game_address::save_preferences, 1}, {"pref_rounds", game_address::save_rounds, 1}, {"pref_round_time", game_address::save_round_time, 1},
			{"pref_guard", game_address::save_preferences + 3, 1}, {"pref_csc", game_address::save_preferences + 4, 1}, {"pref_5", game_address::save_preferences + 5, 1}}};

		struct field_ref
		{
			std::string name;
			u32 addr = 0;
			u8 width = 0;
		};
		enum class cmp
		{
			eq,
			ne,
			changed,
			lt,
			gt
		};
		struct predicate
		{
			field_ref field;
			cmp op = cmp::eq;
			u32 value = 0;
		};
		struct dump_req
		{
			u32 addr = 0, size = 0;
		};
		struct command
		{
			u32 seq = 0;
			std::string op; // observe | press | wait | checkpoint | stop
			u16 digital1 = 0, digital2 = 0;
			u32 hold_polls = 3, release_polls = 6, stable_polls = 2, timeout_polls = 600;
			bool ack_any = false;
			std::vector<predicate> ack;
			std::vector<dump_req> dumps;
		};
		// Pad facts the checkpoint predicate needs, gathered by the caller at the same poll.
		struct pad_facts
		{
			bool virtual_pads = false, port1_neutral = false;
		};

		static std::optional<field_ref> resolve_field(std::string_view name)
		{
			for (const auto& f : known_fields)
				if (name == f.name)
					return field_ref{f.name, f.addr, f.width};
			// Generic reads: u8:0xADDR, u16:0xADDR, u32:0xADDR.
			const auto colon = name.find(':');
			if (colon == std::string_view::npos)
				return std::nullopt;
			const auto kind = name.substr(0, colon);
			const u8 width = kind == "u8" ? 1 : kind == "u16" ? 2 :
			                                kind == "u32"     ? 4 :
			                                                    0;
			if (!width)
				return std::nullopt;
			const std::string addr_text(name.substr(colon + 1));
			char* end = nullptr;
			const u64 addr = std::strtoull(addr_text.c_str(), &end, 0);
			if (!end || *end || addr > 0xfffffffcull)
				return std::nullopt;
			return field_ref{std::string(name), static_cast<u32>(addr), width};
		}
	};
} // namespace pbd
