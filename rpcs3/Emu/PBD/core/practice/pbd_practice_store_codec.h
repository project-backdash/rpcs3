#pragma once

#include "Emu/PBD/core/practice/pbd_practice_store_model.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::practice_store
{
	std::string default_slot_name(u32 index);
	recordings empty_recordings(u32 character);

	// The take's words as base64url without padding, each word little-endian.
	std::string encode_words(const std::vector<u16>& words);
	// Refuses any other character, a length that is not whole words, and padding bits that are not zero.
	std::optional<std::vector<u16>> decode_words(std::string_view text);

	inline constexpr std::array<std::string_view, pbd::practice::game_option_count> game_option_names{"dummyAction", "counterHit",
		"inputDisplay", "attackData", "hitAnalysis"};

	// The numbers of Defense's rows in profile.json and in a saved set: calls field(name, row, lowest, highest) for each, in
	// the order they are written. Reading, writing and checking a file all go through it.
	inline void defense_fields(auto& rows, auto&& field)
	{
		using namespace pbd::practice::movement;
		field("movement", rows.movement, 0, preset_count - 1);
		field("wavedashSpeed", rows.wavedash_speed, min_wavedash_speed, max_wavedash_speed);
		field("wavedashEnd", rows.wavedash_end, 0, wavedash_end_count - 1);
		field("dashEnd", rows.dash_end, 0, dash_end_count - 1);
	}

	namespace detail
	{
		// Adds one field to an object; the writers below list a file's fields in the order they are written.
		inline void put(pbd::json::json_value& object, std::string key, pbd::json::json_value value)
		{
			object.fields.emplace_back(std::move(key), std::move(value));
		}
		inline pbd::json::json_value code(auto value)
		{
			return pbd::json::json_value::number(static_cast<u32>(value));
		}
	} // namespace detail

	dummy_rows read_dummy_rows(const pbd::json::json_value& value);
	pbd::json::result<recordings> read_recordings(const pbd::json::json_value& value, u32 character);
	pbd::json::json_value defense_json(const defense_rows& rows);
	pbd::json::json_value slot_json(const slot& value);
	pbd::json::json_value recordings_json(const recordings& value, std::string_view saved_at);

	// An unreadable document or another schema is refused (the caller sets the file aside); values are clamped.
	pbd::json::result<profile> parse_profile(std::string_view text);
	// A file written for another character is refused like an unreadable one.
	pbd::json::result<recordings> parse_recordings(std::string_view text, u32 character);
	std::string serialize(const profile& value, std::string_view saved_at);
	std::string serialize(const recordings& value, std::string_view saved_at);

	// Offense's Action After a Hit or Block may name a slot only while that slot holds a take; otherwise it is None.
	void drop_empty_reaction(offense_rows& rows, const recordings& slots);
} // namespace pbd::practice_store
