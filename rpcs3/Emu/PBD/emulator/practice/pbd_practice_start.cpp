#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"

#include "Emu/PBD/core/practice/pbd_practice_display_model.h"
#include "Emu/PBD/core/practice/pbd_practice_stage.h"

namespace pbd::practice::start
{
	// "custom": {"items": four item ids (65535 none), "colours": three colours (255 the model's own)}, as the player record
	// holds them.
	static bool parse_custom(const json::json_value& value, std::optional<custom_look::look>& out)
	{
		const auto* items = value.find("items");
		const auto* colours = value.find("colours");
		if (!items || items->kind != json::json_kind::array || items->items.size() != custom_look::item_slots || !colours ||
			colours->kind != json::json_kind::array || colours->items.size() != custom_look::colour_parts || value.fields.size() != 2)
			return false;
		custom_look::look wanted;
		for (std::size_t slot = 0; slot < custom_look::item_slots; ++slot)
		{
			std::uint32_t item = 0;
			if (!json::number32(&items->items[slot], 1, 0xffff, item) || (item >= 0x8000 && item != 0xffff))
				return false;
			wanted.items[slot] = static_cast<std::uint16_t>(item);
		}
		for (std::size_t part = 0; part < custom_look::colour_parts; ++part)
		{
			std::uint32_t colour = 0;
			if (!json::number32(&colours->items[part], 0, 0xff, colour) || (colour > 11 && colour != 255))
				return false;
			wanted.colours[part] = static_cast<std::int8_t>(static_cast<std::uint8_t>(colour));
		}
		out = wanted;
		return true;
	}

	json::result<request> parse(std::string_view text)
	{
		auto parsed = json::json_parser(text, json::max_json_nodes, json::max_file_bytes, json::max_file_bytes).parse();
		if (!parsed.value)
			return {{}, parsed.error};
		const auto& value = *parsed.value;
		request out;
		if (!json::is(value.find("schema"), "pbd-practice-start-1") ||
			!json::identifier(value.find("id")) || !json::identifier(value.find("characterId")) ||
			!json::number32(value.find("characterRow"), 0, supported_game::max_character_row, out.character_row) ||
			!json::number32(value.find("costume"), 0, 4, out.costume) ||
			!json::number32(value.find("stage"), 0, 255, out.stage) || !stage::valid(out.stage))
			return {{}, "invalid_practice_start"};
		bool valid_look = false;
		if (const auto* custom = value.find("custom"))
		{
			valid_look = parse_custom(*custom, out.custom) && out.costume == 0;
			if (!valid_look)
				out.custom = custom_look::look{out.character_row};
		}
		if (const auto* portrait = value.find("portrait"))
		{
			if (portrait->kind != json::json_kind::boolean || !out.custom || out.costume != 0 || (portrait->truth && !valid_look))
				return {{}, "invalid_practice_portrait"};
			out.portrait = portrait->truth;
		}
		out.id = value.find("id")->text;
		return {std::move(out), {}};
	}

	std::optional<selection> resolve(const request& wanted, const pbd::hidden_selection::tables& tables,
		std::uint32_t default_dummy)
	{
		const auto original = pbd::hidden_selection::resolve(tables, wanted.character_row);
		if (!original || wanted.costume > 4 || !stage::valid(wanted.stage))
			return {};
		// Option zero keeps the chosen roster row. Other options follow the game's verified costume list.
		std::vector<std::uint32_t> rows{wanted.character_row};
		for (const auto row : tables.costumes[original->character].rows)
			if (row != wanted.character_row)
				rows.push_back(row);
		if (wanted.costume >= rows.size() || !pbd::hidden_selection::resolve(tables, rows[wanted.costume]))
			return {};
		if (!pbd::hidden_selection::resolve(tables, default_dummy))
			default_dummy = rows[wanted.costume];
		// Mirror fighters need different costume rows or the stock selector substitutes the dummy's choice.
		if (default_dummy == rows[wanted.costume])
			for (const auto row : tables.costumes[original->character].rows)
				if (row != default_dummy && pbd::hidden_selection::resolve(tables, row))
				{
					default_dummy = row;
					break;
				}
		return selection{{rows[wanted.costume], default_dummy}, wanted.stage};
	}

	progress watch::step(const snapshot& now)
	{
		if (now.scene_read && now.mode != supported_game::practice_mode)
			return progress::refused;
		if (!now.scene_read || !practice_fight(now.mode, now.scene, now.pending) || !now.models_ready)
		{
			previous.reset();
			advancing = 0;
			return progress::waiting;
		}
		if (now.rows != wanted.rows || now.stage != wanted.stage)
			return progress::refused;
		advancing = previous && now.counter == *previous + 1 ? advancing + 1 : 0;
		previous = now.counter;
		return advancing >= 3 ? progress::ready : progress::waiting;
	}
} // namespace pbd::practice::start
