#include "Emu/PBD/core/practice/pbd_practice_store_codec.h"

#include "Emu/PBD/core/practice/pbd_dummy_move_store.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/core/util/pbd_bytes.h"

#include <algorithm>
#include <charconv>

namespace pbd::practice_store
{
	using detail::code;
	using detail::put;
	using pbd::json::json_kind;
	using pbd::json::json_value;

	namespace
	{
		// A number within 0..2^53 clamped into [low, high]; anything else (absent, a string, a negative) is the fallback.
		u32 clamped(const json_value* value, u32 low, u32 high, u32 fallback)
		{
			std::uint64_t read = 0;
			if (!pbd::json::number(value, 0, pbd::json::max_safe_integer, read))
				return fallback;
			return read < low ? low : read > high ? high :
			                                        static_cast<u32>(read);
		}
		bool flag(const json_value* value, bool fallback)
		{
			bool read = fallback;
			return pbd::json::boolean(value, read) ? read : fallback;
		}
		std::optional<u32> exact(const json_value* value, u32 high)
		{
			u32 read = 0;
			if (!pbd::json::number32(value, 0, high, read))
				return std::nullopt;
			return read;
		}
		// A choice saved by its number; anything but one of the choices leaves the default.
		template <typename Choice>
		void read_choice(const json_value* value, u32 count, Choice& choice)
		{
			if (const auto saved = exact(value, count - 1))
				choice = static_cast<Choice>(*saved);
		}

		// Offense's rows; the header has Defense's.
		void offense_fields(auto& rows, auto&& field)
		{
			using namespace pbd::practice::movement;
			field("movement", rows.movement, 0, preset_count - 1);
			field("wavedashSpeed", rows.wavedash_speed, min_wavedash_speed, max_wavedash_speed);
			field("reactionKind", rows.reaction.kind, 0, pbd::practice::after_contact_kinds - 1);
			field("reactionInput", rows.reaction.input, 0, reaction_input_count - 1);
			field("reactionSlot", rows.reaction.slot, 0, slot_count - 1);
			field("counted", rows.counted, 0, pbd::practice::contact_counted_count - 1);
			field("times", rows.times, pbd::practice::min_reaction_times, pbd::practice::max_reaction_times);
		}
		// Reads one such field: a number out of range is brought to the nearer end, anything else leaves the default.
		auto field_reader(const json_value& object)
		{
			return [&object]<typename Row>(const char* name, Row& row, u32 low, u32 high)
			{
				row = static_cast<Row>(clamped(object.find(name), low, high, static_cast<u32>(row)));
			};
		}
		// Writes one field of offense_fields or defense_fields.
		auto field_writer(json_value& object)
		{
			return [&object](const char* name, auto row, u32, u32)
			{
				put(object, name, code(row));
			};
		}

		pbd::practice::display_settings read_displays(const json_value* value)
		{
			pbd::practice::display_settings out;
			if (!value || value->kind != json_kind::object)
				return out;
			for (const auto& row : pbd::practice::display_table)
				out.*row.setting = flag(value->find(row.saved_name), out.*row.setting);
			return out;
		}
		// All five options or none: a partial set cannot be restored in the game's one commit.
		std::optional<game_options> read_game_options(const json_value* value)
		{
			if (!value || value->kind != json_kind::object)
				return std::nullopt;
			game_options out{};
			for (std::size_t i = 0; i < out.size(); ++i)
			{
				const auto* item = value->find(game_option_names[i]);
				if (!item || item->kind != json_kind::number)
					return std::nullopt;
				out[i] = clamped(item, 0, pbd::practice::game_option_maximum[i], 0);
			}
			return restorable_options(out);
		}
		// The Action After a Hit or Block of a profile from before reactionKind (its afterContact option and Movement row).
		pbd::practice::contact_reaction legacy_reaction(u32 after_contact, pbd::practice::movement::preset movement)
		{
			using pbd::practice::movement::preset;
			using pbd::practice::movement::reaction_input;
			if (after_contact >= 2)
				return {pbd::practice::after_contact::action, (std::min)(after_contact - 2, slot_count - 1)};
			if (after_contact != 1)
				return {};
			constexpr std::array<std::pair<preset, reaction_input>, 6> inputs{{{preset::backdash, reaction_input::backdash},
				{preset::sidestep_left, reaction_input::sidestep_left}, {preset::sidestep_right, reaction_input::sidestep_right},
				{preset::sidewalk_left, reaction_input::sidewalk_left}, {preset::sidewalk_right, reaction_input::sidewalk_right},
				{preset::crouch, reaction_input::crouch}}};
			for (const auto& [kind, input] : inputs)
				if (kind == movement)
					return {pbd::practice::after_contact::movement, 0, input};
			return {};
		}
		// Keys are base characters in decimal; any other key, and any entry that is not an object, is left out.
		std::map<u32, dummy_rows> read_dummies(const json_value* value)
		{
			std::map<u32, dummy_rows> out;
			if (!value || value->kind != json_kind::object)
				return out;
			for (const auto& [key, item] : value->fields)
			{
				u32 character = 0;
				const auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), character);
				if (error != std::errc{} || end != key.data() + key.size() || key.empty() || (key.size() > 1 && key[0] == '0') ||
					character >= character_count || item.kind != json_kind::object)
					continue;
				out[character] = read_dummy_rows(item);
			}
			return out;
		}
		// The counts are cut to fit the take, in the order playback removes them: the stop chord's tail, then the leading and
		// the trailing neutral frames.
		void fit_counts(slot& out)
		{
			const u32 size = static_cast<u32>(out.words.size());
			out.stop_chord = std::min(out.stop_chord, size);
			out.leading_neutral = std::min(out.leading_neutral, size - out.stop_chord);
			out.trailing_neutral = std::min(out.trailing_neutral, size - out.stop_chord - out.leading_neutral);
		}
		// Older versions also saved an "enabled" flag and an "interval" for each slot. No menu ever set them, so they are ignored.
		slot read_slot(const json_value& value, u32 index)
		{
			slot out;
			out.name = default_slot_name(index);
			if (value.kind != json_kind::object)
				return out;
			const auto* words = value.find("words");
			auto decoded = words && words->kind == json_kind::string ? decode_words(words->text) : std::nullopt;
			if (decoded)
				out.words = std::move(*decoded);
			if (out.words.size() > max_take_words)
				out.words.resize(max_take_words);
			out.leading_neutral = clamped(value.find("leadingNeutral"), 0, max_take_words, 0);
			out.trailing_neutral = clamped(value.find("trailingNeutral"), 0, max_take_words, 0);
			out.stop_chord = clamped(value.find("stopChord"), 0, max_take_words, 0);
			fit_counts(out);
			out.trim = flag(value.find("trim"), true);
			if (pbd::json::plain_text(value.find("name"), 1, max_slot_name_bytes))
				out.name = value.find("name")->text;
			out.frequency = clamped(value.find("frequency"), pbd::practice::min_frequency, pbd::practice::max_frequency, 1);
			// Moves are kept only as a whole valid choice: a broken list leaves the recording.
			if (const auto moves = practice::dummy_move::read_reaction(value.find("moves")); moves && moves->kind == practice::dummy_move::source::moves)
				out.moves = moves->ids;
			return out;
		}
		json_value dummy_json(const dummy_rows& rows)
		{
			auto offense = json_value::object();
			offense_fields(rows.offense, field_writer(offense));
			return json_value::object({{"offense", std::move(offense)}, {"defense", defense_json(rows.defense)}, {"wakeup", code(rows.offense.wakeup)},
				{"throwEscape", code(rows.offense.throw_escape)}, {"reactions", practice::dummy_move::encode(rows.reactions)}});
		}
		json_value displays_json(const pbd::practice::display_settings& displays)
		{
			auto out = json_value::object();
			for (const auto& row : pbd::practice::display_table)
				put(out, row.saved_name, json_value::boolean(displays.*row.setting));
			return out;
		}
	} // namespace

	std::string default_slot_name(u32 index)
	{
		return "Slot " + std::to_string(index + 1);
	}

	recordings empty_recordings(u32 character)
	{
		recordings out;
		out.character = character;
		for (u32 i = 0; i < slot_count; ++i)
			out.slots[i].name = default_slot_name(i);
		return out;
	}

	std::string encode_words(const std::vector<u16>& words)
	{
		std::vector<std::uint8_t> bytes;
		bytes.reserve(words.size() * 2);
		for (const u16 word : words)
		{
			bytes.push_back(static_cast<std::uint8_t>(word));
			bytes.push_back(static_cast<std::uint8_t>(word >> 8));
		}
		return pbd::base64::encode(bytes, pbd::base64::alphabet::url);
	}

	std::optional<std::vector<u16>> decode_words(std::string_view text)
	{
		const auto bytes = pbd::base64::decode(text, pbd::base64::alphabet::url);
		if (!bytes || bytes->size() % 2)
			return std::nullopt;
		std::vector<u16> words(bytes->size() / 2);
		for (std::size_t i = 0; i < words.size(); ++i)
			words[i] = pbd::bytes::load<u16>(*bytes, 2 * i);
		return words;
	}

	dummy_rows read_dummy_rows(const json_value& value)
	{
		dummy_rows out;
		read_choice(value.find("wakeup"), pbd::practice::wakeup_option_count, out.offense.wakeup);
		read_choice(value.find("throwEscape"), pbd::practice::throw_escape_option_count, out.offense.throw_escape);
		if (const auto reactions = practice::dummy_move::read_settings(value.find("reactions")))
			out.reactions = *reactions;
		if (const auto* offense = value.find("offense"); offense && offense->kind == json_kind::object)
		{
			offense_fields(out.offense, field_reader(*offense));
			// A profile from before these fields keeps its row as afterContact, mapped to the new reaction kinds.
			if (!offense->find("reactionKind") && offense->find("afterContact"))
				out.offense.reaction = legacy_reaction(clamped(offense->find("afterContact"), 0, 9, 0), out.offense.movement);
		}
		if (const auto* defense = value.find("defense"); defense && defense->kind == json_kind::object)
			defense_fields(out.defense, field_reader(*defense));
		return out;
	}

	pbd::json::result<profile> parse_profile(std::string_view text)
	{
		auto parsed = pbd::json::json_parser(text, max_nodes, pbd::json::max_file_bytes, max_string_bytes).parse();
		if (!parsed.value)
			return {{}, parsed.error};
		const auto& value = *parsed.value;
		if (value.kind != json_kind::object || !pbd::json::is(value.find("schema"), profile_schema))
			return {{}, "bad_schema"};
		profile out;
		out.mode = pbd::json::is(value.find("trainingMode"), "defense") ? pbd::practice::training_mode::defense :
		                                                                  pbd::practice::training_mode::offense;
		out.displays = read_displays(value.find("display"));
		for (std::size_t i = 0; i < restart_names.size(); ++i)
			if (pbd::json::is(value.find("restartPosition"), restart_names[i]))
				out.restart = static_cast<restart_position>(i);
		out.dummy_back = pbd::json::is(value.find("dummyDirection"), "back");
		out.switch_positions = flag(value.find("switchPositions"), false);
		out.input_delay = clamped(value.find("inputDelay"), 0, pbd::practice::max_input_delay, 0);
		out.options = read_game_options(value.find("gameOptions"));
		read_choice(value.find("dummyGuard"), pbd::practice::guard_option_count, out.guard);
		out.counter_hit_random = flag(value.find("counterHitRandom"), false);
		out.dummies = read_dummies(value.find("dummies"));
		if (const auto* pick = value.find("lastPick"))
		{
			last_pick saved;
			if (pbd::json::number32(pick->find("playerRow"), 0, max_character_row, saved.player_row) &&
				pbd::json::number32(pick->find("dummyRow"), 0, max_character_row, saved.dummy_row) &&
				pbd::json::number32(pick->find("stage"), 0, 255, saved.stage))
				out.pick = saved;
		}
		return {std::move(out), {}};
	}

	pbd::json::result<recordings> read_recordings(const json_value& value, u32 character)
	{
		if (value.kind != json_kind::object || !pbd::json::is(value.find("schema"), recordings_schema))
			return {{}, "bad_schema"};
		if (exact(value.find("character"), character_count - 1) != character)
			return {{}, "bad_character"};
		auto out = empty_recordings(character);
		if (const auto* playback = value.find("playback"); playback && playback->kind == json_kind::object)
			out.interval = clamped(playback->find("interval"), 0, max_interval, default_interval);
		if (const auto* slots = value.find("slots"); slots && slots->kind == json_kind::array)
			for (std::size_t i = 0; i < std::min<std::size_t>(slots->items.size(), slot_count); ++i)
				out.slots[i] = read_slot(slots->items[i], static_cast<u32>(i));
		return {std::move(out), {}};
	}

	pbd::json::result<recordings> parse_recordings(std::string_view text, u32 character)
	{
		auto parsed = pbd::json::json_parser(text, max_nodes, pbd::json::max_file_bytes, max_string_bytes).parse();
		if (!parsed.value)
			return {{}, parsed.error};
		return read_recordings(*parsed.value, character);
	}

	void drop_empty_reaction(offense_rows& rows, const recordings& slots)
	{
		if (rows.reaction.kind == pbd::practice::after_contact::action &&
			(rows.reaction.slot >= slots.slots.size() || (slots.slots[rows.reaction.slot].words.empty() && slots.slots[rows.reaction.slot].moves.empty())))
			rows.reaction = {};
	}

	json_value defense_json(const defense_rows& rows)
	{
		auto out = json_value::object();
		defense_fields(rows, field_writer(out));
		return out;
	}

	std::string serialize(const profile& value, std::string_view saved_at)
	{
		auto out = json_value::object();
		put(out, "schema", json_value::string(std::string(profile_schema)));
		put(out, "savedAt", json_value::string(std::string(saved_at)));
		put(out, "trainingMode", json_value::string(value.mode == pbd::practice::training_mode::defense ? "defense" : "offense"));
		put(out, "display", displays_json(value.displays));
		put(out, "restartPosition", json_value::string(std::string(restart_names[static_cast<std::size_t>(value.restart)])));
		put(out, "dummyDirection", json_value::string(value.dummy_back ? "back" : "front"));
		put(out, "switchPositions", json_value::boolean(value.switch_positions));
		put(out, "inputDelay", code(value.input_delay));
		if (value.options)
		{
			auto options = json_value::object();
			for (std::size_t i = 0; i < value.options->size(); ++i)
				put(options, std::string(game_option_names[i]), code((*value.options)[i]));
			put(out, "gameOptions", std::move(options));
		}
		put(out, "dummyGuard", code(value.guard));
		put(out, "counterHitRandom", json_value::boolean(value.counter_hit_random));
		auto dummies = json_value::object();
		for (const auto& [character, rows] : value.dummies)
			put(dummies, std::to_string(character), dummy_json(rows));
		put(out, "dummies", std::move(dummies));
		if (value.pick)
			put(out, "lastPick",
				json_value::object(
					{{"playerRow", code(value.pick->player_row)}, {"dummyRow", code(value.pick->dummy_row)}, {"stage", code(value.pick->stage)}}));
		return pbd::json::serialize(out) + '\n';
	}

	json_value slot_json(const slot& value)
	{
		auto out = json_value::object();
		put(out, "words", json_value::string(encode_words(value.words)));
		put(out, "leadingNeutral", code(value.leading_neutral));
		put(out, "trailingNeutral", code(value.trailing_neutral));
		put(out, "stopChord", code(value.stop_chord));
		put(out, "trim", json_value::boolean(value.trim));
		put(out, "name", json_value::string(value.name));
		put(out, "frequency", code(value.frequency));
		if (!value.moves.empty())
			put(out, "moves", practice::dummy_move::encode(practice::dummy_move::reaction{practice::dummy_move::source::moves, 0, value.moves}));
		return out;
	}

	json_value recordings_json(const recordings& value, std::string_view saved_at)
	{
		auto slots = json_value::array();
		for (const auto& each : value.slots)
			slots.items.push_back(slot_json(each));
		auto out = json_value::object();
		put(out, "schema", json_value::string(std::string(recordings_schema)));
		put(out, "character", code(value.character));
		put(out, "savedAt", json_value::string(std::string(saved_at)));
		put(out, "playback", json_value::object({{"interval", code(value.interval)}}));
		put(out, "slots", std::move(slots));
		return out;
	}

	std::string serialize(const recordings& value, std::string_view saved_at)
	{
		return pbd::json::serialize(recordings_json(value, saved_at)) + '\n';
	}
} // namespace pbd::practice_store
