#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/core/match/pbd_select_timer.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

// Selection is a local digital input producer. It never writes a cursor, character row, stage or stage-list bit;
// the stock handlers resolve those values and the battle readback must match before physical input is released.
namespace pbd::hidden_selection
{
	using u32 = std::uint32_t;
	using u16 = std::uint16_t;
	inline constexpr std::array<u16, 4> directions{pad_bits::up, pad_bits::down, pad_bits::left, pad_bits::right};
	inline constexpr std::array<u16, 5> confirms{pad_bits::square, pad_bits::triangle, pad_bits::cross, pad_bits::circle, pad_bits::start};
	// The select screen's input call, which receives its work in r3 and the player records in r4, and that call's return
	// address; then the stage choice input handler, where state 13 dispatches.
	inline constexpr u32 select_input = 0xb0cf0, select_input_return = 0x5b3ec, stage_choice_handler = 0xb13a4;
	struct cell
	{
		u16 character = 0;
		std::array<std::uint8_t, 4> neighbor{};
	};
	struct row
	{
		u16 character = 0, variant = 0;
	};
	struct variants
	{
		std::vector<u32> rows;
	};
	struct tables
	{
		std::array<cell, 36> grid{};
		std::array<row, supported_game::character_row_count> characters{};
		std::array<variants, supported_game::character_count> costumes{};
		std::array<std::uint8_t, 25> buttons{};
		std::uint64_t availability = 0;
		bool verified = false;
		bool ban_jinpachi = false;
	};
	// The samples a selection may take from its origin before it is refused: the previous game's exit, both fighters, the
	// handicap, the stage lists and the VS load.
	inline constexpr u32 selection_samples = 3600;
	// `repick`: that side picks again in the open select; the other side is still steered to its frozen row and the
	// stage owner steers the stage.
	struct request
	{
		u32 left_row = 0, right_row = 0, stage = 0, rounds = 3, local_role = 0;
		std::optional<u32> repick;
		u32 limit = selection_samples;
	};
	struct observation
	{
		u32 scene = 0, subscene = 0, mode = 0, grid_mode = 0, state = 0, pad_role = 0;
		u32 cursor = 0, base_character = 0, committed_row = 0xffffffffu, handicap = 100;
		u32 stage_mode = 0, stage_cursor = 0, stage_owner = 0;
		std::vector<u32> new_stages, old_stages;
		u32 applied_left = 0, applied_right = 0, applied_stage = 0, applied_rounds = 0;
		bool verified = false, applied_verified = false;
	};
	struct plan
	{
		u32 cursor = 0, character = 0, row = 0;
		u16 confirm = 0;
	};
	inline bool supported_availability(std::uint64_t value)
	{
		// Verified VS saves: every normal fighter is available; fighter 34, the boss, may not be.
		return value == 0x3ffffffffull || value == 0x7ffffffffull;
	}
	bool cursor_available(const tables& value, u32 cursor);
	std::optional<u32> directional_neighbor(const tables& value, u32 source, std::size_t direction);
	std::optional<plan> resolve(const tables& value, u32 wanted);
	std::optional<u16> move_toward(const tables& value, u32 source, u32 wanted);
	// The word that picks the wanted fighter, costume and stage in the select, one boundary at a time.
	class driver
	{
		request wanted{};
		tables mapping{};
		plan local{};
		u32 origin = 0, last_source = 0;
		u16 last_pad = 0;
		bool begun = false, sampled = false, complete_ = false;
		const char* error_ = nullptr;
		u16 reject(const char* reason)
		{
			error_ = reason;
			return 0;
		}

		u16 choose_character(const observation& now, bool press, const tables* live);
		u16 choose_stage(const observation& now, bool press);
		u16 choose(u32 source, const observation& now, u16 physical, const tables* live);

	public:
		bool begin(request value, tables native, u32 first_source);
		bool active() const
		{
			return begun && !complete_ && !error_;
		}
		// A fixed selection runs behind the loading card, with the game muted. A repick runs in the open select.
		bool hidden() const
		{
			return active() && !wanted.repick;
		}
		// Whether this PC's word comes from the driver rather than its player. The chooser of a repick plays its own select; only
		// the stage, when this PC owns it, is still steered.
		bool owns_input() const
		{
			return active() && wanted.repick != wanted.local_role;
		}
		bool healthy() const
		{
			return !error_;
		}
		bool complete() const
		{
			return complete_;
		}
		const char* error() const
		{
			return error_;
		}
		u32 target_cursor() const
		{
			return local.cursor;
		}
		u16 confirm_button() const
		{
			return local.confirm;
		}
		// A repeated source returns its frozen word. Corrections consume already published input, not a second observation.
		u16 sample(u32 source, const observation& now, u16 physical, const tables* live = nullptr);
	};

	// What the running game holds. The rules above take these values as arguments, so their tests need no running game.
	bool pinned_binary();
	std::optional<tables> read_native_tables(std::string* refusal = nullptr);
	std::optional<observation> read_native_observation(u32 role);
} // namespace pbd::hidden_selection
