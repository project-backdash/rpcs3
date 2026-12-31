#include "Emu/PBD/core/customs/pbd_custom_wire.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <algorithm>

namespace pbd::custom_wire
{
	namespace
	{
		constexpr u8 maximum_wire_colour = 11;

		bool empty(std::span<const u8, look_bytes> value)
		{
			return std::all_of(value.begin(), value.end(), [](u8 byte)
				{
					return byte == 0xff;
				});
		}
	} // namespace

	bool enabled()
	{
		const auto* value = pbd::configuration::current().find("PBD_CUSTOM_LOOKS");
		return value && std::string_view(value) == "1";
	}

	std::optional<look> unpack(std::span<const u8, look_bytes> value)
	{
		if (value[0] > pbd::supported_game::max_character_row)
			return {};
		look out{value[0]};
		for (u32 part = 0; part < item_slots; ++part)
		{
			const u16 item = pbd::bytes::be16(value.data() + 1 + part * 2);
			if (!item || (item >= 0x8000 && item != no_item))
				return {};
			out.items[part] = item;
		}
		for (u32 part = 0; part < colour_parts; ++part)
		{
			const u8 colour = value[9 + part];
			if (colour != 0xff && colour > maximum_wire_colour)
				return {};
			out.colours[part] = static_cast<s8>(colour);
		}
		return out;
	}

	bytes pack(const look& value)
	{
		bytes out{};
		out[0] = static_cast<u8>(value.row);
		for (u32 part = 0; part < item_slots; ++part)
			pbd::bytes::put_be16(out.data() + 1 + part * 2, value.items[part]);
		for (u32 part = 0; part < colour_parts; ++part)
			out[9 + part] = static_cast<u8>(value.colours[part]);
		return out;
	}

	std::optional<std::vector<u8>> read_table(std::string_view text)
	{
		if (text.empty() || text.size() > maximum_bytes / 3 * 4 || text.size() % (block_bytes / 3 * 4))
			return {};
		auto out = pbd::base64::decode(text, pbd::base64::alphabet::standard);
		if (!out)
			return {};
		for (std::size_t block = 0; block < out->size(); block += block_bytes)
		{
			bool populated = false;
			for (std::size_t at = block; at < block + block_bytes; at += look_bytes)
			{
				const std::span<const u8, look_bytes> value(out->data() + at, look_bytes);
				if (empty(value))
					continue;
				if (!unpack(value))
					return {};
				populated = true;
			}
			if (!populated)
				return {};
		}
		return out;
	}

	std::vector<u8> table_field(const json* value)
	{
		if (value && value->kind == pbd::json::json_kind::string)
			if (auto table = read_table(value->text))
				return std::move(*table);
		return {};
	}

	std::optional<drawn> resolve(u32 slot, std::span<const u8> table, u32 row)
	{
		if (!slot || slot > slot_count || row > pbd::supported_game::max_character_row || table.empty() ||
			table.size() > maximum_bytes || table.size() % block_bytes)
			return {};
		std::optional<drawn> out;
		for (std::size_t block = 0; block < table.size(); block += block_bytes)
		{
			const auto at = block + (slot - 1) * look_bytes;
			if (table[at] != row)
				continue;
			if (out)
				return {};
			drawn found{slot};
			std::copy_n(table.data() + at, look_bytes, found.value.begin());
			if (!unpack(found.value))
				return {};
			out = found;
		}
		return out;
	}

	std::optional<drawn> resolve(const pick& value, u32 row)
	{
		return resolve(value.slot, value.table, row);
	}

	std::array<std::optional<look>, 2 * slot_count> choices(const std::vector<u8>& table, u32 fighter)
	{
		std::array<std::optional<look>, 2 * slot_count> out{};
		for (u32 slot = 1; slot <= slot_count; ++slot)
			for (u32 row = 0; row < custom_look::selectable_rows; ++row)
			{
				const auto* entry = catalogue_row(row);
				if (!entry || !entry->dressable || entry->fighter != fighter)
					continue;
				const auto found = resolve(slot, table, row);
				if (!found)
					continue;
				const auto normal = normalise(*unpack(found->value));
				if (!normal)
					continue;
				auto& first = out[slot - 1];
				if (!first)
					first = normal;
				else if (first->row == kuma_row && row == panda_row)
					out[slot_count + slot - 1] = normal;
				else
				{
					// Only the two bears own separate slots. Leave a conflicting slot out altogether.
					first.reset();
					out[slot_count + slot - 1].reset();
					break;
				}
			}
		return out;
	}

	json drawn_json(const drawn& value)
	{
		return json::object({{"slot", json::number(value.slot)}, {"bytes", json::string(pbd::json::lower_hex(value.value))}});
	}

	std::optional<drawn> read_drawn(const json* value, std::optional<u32> row)
	{
		if (!value || value->kind != pbd::json::json_kind::object || value->fields.size() != 2)
			return {};
		drawn out;
		const auto* text = value->find("bytes");
		if (!pbd::json::number32(value->find("slot"), 1, slot_count, out.slot) || !text ||
			text->kind != pbd::json::json_kind::string || text->text.size() != look_bytes * 2)
			return {};
		if (!pbd::json::parse_lower_hex(text->text, out.value))
			return {};
		if (row ? out.value[0] != *row : out.value[0] >= custom_look::selectable_rows)
			return {};
		return unpack(out.value) ? std::optional(out) : std::nullopt;
	}

	bool capsule_matches(const json& capsule, const std::array<u32, 2>& rows, const pair& expected)
	{
		const auto* players = capsule.find("players");
		if (!players)
			return !expected[0] && !expected[1];
		if (players->kind != pbd::json::json_kind::array || players->items.size() != 2)
			return false;
		for (std::size_t side = 0; side < 2; ++side)
		{
			const auto* field = players->items[side].find("look");
			const auto actual = read_drawn(field, rows[side]);
			if ((field && !actual) || actual != expected[side])
				return false;
		}
		return true;
	}

	bool capsule_matches_tables(const json& capsule, const std::array<std::vector<u8>, 2>& tables)
	{
		const auto *players = capsule.find("players"), *selection = capsule.find("selection");
		if (!players || players->kind != pbd::json::json_kind::array || players->items.size() != 2 || !selection)
			return false;
		for (u32 side = 0; side < 2; ++side)
		{
			u32 row = 0;
			if (!pbd::json::number32(selection->find(side ? "rightRow" : "leftRow"), 0, pbd::supported_game::max_character_row, row))
				return false;
			if (const auto* value = players->items[side].find("look"))
			{
				const auto drawn = read_drawn(value, row);
				if (!drawn || resolve(drawn->slot, tables[side], row) != drawn)
					return false;
			}
		}
		return true;
	}
} // namespace pbd::custom_wire
