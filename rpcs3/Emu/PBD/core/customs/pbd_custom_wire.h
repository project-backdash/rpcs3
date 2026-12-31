#pragma once

#include "Emu/PBD/core/customs/pbd_custom_look.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <span>
#include <string_view>
#include <vector>

// Transport validation preserves the agreed bytes; catalogue validation happens only when preparing the player card.
// This keeps a recording's identity stable even when an unsupported item makes both games draw the default costume.
namespace pbd::custom_wire
{
	using namespace pbd::custom_look;
	using json = pbd::json::json_value;
	inline constexpr std::size_t look_bytes = 12, slot_count = 10, block_bytes = look_bytes * slot_count, maximum_bytes = block_bytes * 35;
	inline constexpr std::string_view capsule_schema = "pbd-game-start-capsule-draft-4";
	using bytes = std::array<u8, look_bytes>;
	struct drawn
	{
		u32 slot = 0;
		bytes value{};
		bool operator==(const drawn&) const = default;
	};
	struct pick
	{
		u32 slot = 0;
		std::vector<u8> table;
		bool operator==(const pick&) const = default;
	};
	using pair = std::array<std::optional<drawn>, 2>;
	bool enabled();
	std::optional<look> unpack(std::span<const u8, look_bytes> value);
	bytes pack(const look& value);

	// Each block is a multiple of three bytes, so canonical base64 has no padding or unused bits.
	std::optional<std::vector<u8>> read_table(std::string_view text);
	std::vector<u8> table_field(const json* value);
	std::optional<drawn> resolve(u32 slot, std::span<const u8> table, u32 row);
	std::optional<drawn> resolve(const pick& value, u32 row);
	// The second ten hold Panda's looks where Kuma has the same slot number. The two share a fighter in the game.
	// All other slot conflicts and ambiguous rows are omitted.
	std::array<std::optional<look>, 2 * slot_count> choices(const std::vector<u8>& table, u32 fighter);
	json drawn_json(const drawn& value);
	// Local picture and Customize requests omit the expected row and accept any selectable row.
	std::optional<drawn> read_drawn(const json* value, std::optional<u32> row);
	bool capsule_matches(const json& capsule, const std::array<u32, 2>& rows, const pair& expected);
	bool capsule_matches_tables(const json& capsule, const std::array<std::vector<u8>, 2>& tables);
} // namespace pbd::custom_wire
