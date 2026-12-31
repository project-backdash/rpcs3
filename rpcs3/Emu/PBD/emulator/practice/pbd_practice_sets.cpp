#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_sets.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"

#include <stdexcept>

namespace pbd::practice_store
{
	bool valid_set_name(std::string_view text)
	{
		const auto value = pbd::json::json_value::string(std::string(text));
		return pbd::json::plain_text(&value, 1, max_set_name_bytes) && text.front() != ' ' && text.back() != ' ';
	}

	std::string set_name(const recording_set* value, u32 position)
	{
		return value && !value->name.empty() ? value->name : "Set " + std::to_string(position + 1);
	}

	bool valid_set_position(u32 character, u32 position)
	{
		return character < character_count && position < recording_set_count;
	}

	std::filesystem::path set_path(const std::filesystem::path& root, u32 character, u32 position)
	{
		return root / "recordings" / std::to_string(character) / ("set-" + std::to_string(position + 1) + ".json");
	}

	u32 action_count(const set_content& value)
	{
		return static_cast<u32>(std::count_if(value.actions.slots.begin(), value.actions.slots.end(), [](const slot& each)
			{
				return !each.words.empty() || !each.moves.empty();
			}));
	}

	bool valid_saved_at(std::string_view text)
	{
		if ((text.size() != 20 && text.size() != 24) || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' ||
			text[16] != ':' || text.back() != 'Z' || (text.size() == 24 && text[19] != '.'))
			return false;
		const auto field = [text](std::size_t first, std::size_t count, u32& out)
		{
			return pbd::env::parse_u32_decimal(text.substr(first, count), out);
		};
		u32 year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, millisecond = 0;
		if (!field(0, 4, year) || !field(5, 2, month) || !field(8, 2, day) || !field(11, 2, hour) || !field(14, 2, minute) || !field(17, 2, second) ||
			(text.size() == 24 && !field(20, 3, millisecond)))
			return false;
		const std::chrono::year_month_day date{std::chrono::year{static_cast<int>(year)}, std::chrono::month{month}, std::chrono::day{day}};
		return date.ok() && hour < 24 && minute < 60 && second < 60;
	}

	std::string serialize_set(const recording_set& value)
	{
		auto out = recordings_json(value.content.actions, value.saved_at);
		detail::put(out, "defense", defense_json(value.content.playback));
		if (!value.name.empty())
		{
			if (!valid_set_name(value.name))
				throw std::runtime_error("Recording set name is invalid");
			detail::put(out, "name", pbd::json::json_value::string(value.name));
		}
		return pbd::json::serialize(out) + '\n';
	}

	pbd::json::result<recording_set> parse_set(std::string_view text, u32 character)
	{
		if (text.size() > max_set_bytes)
			return {{}, "file_too_large"};
		auto parsed = pbd::json::json_parser(text, max_nodes, max_set_bytes, max_string_bytes).parse();
		if (!parsed.value)
			return {{}, parsed.error};
		const auto& value = *parsed.value;
		auto actions = read_recordings(value, character);
		if (!actions.value)
			return {{}, actions.error};
		const auto* saved_at = value.find("savedAt");
		if (!saved_at || saved_at->kind != pbd::json::json_kind::string || !valid_saved_at(saved_at->text))
			return {{}, "bad_saved_at"};
		const auto* name = value.find("name");
		if (name && (name->kind != pbd::json::json_kind::string || !valid_set_name(name->text)))
			return {{}, "bad_set_name"};
		// Existing autosaves have no Defense movement rows; their playback uses the menu defaults.
		const auto rows = read_dummy_rows(value);
		return {recording_set{{std::move(*actions.value), rows.defense}, saved_at->text, name ? name->text : std::string{}}, {}};
	}

	bool valid_content(const set_content& value)
	{
		if (value.actions.character >= character_count || value.actions.interval > max_interval)
			return false;
		for (const auto& each : value.actions.slots)
		{
			if (each.words.size() > max_take_words || each.name.empty() || each.name.size() > max_slot_name_bytes)
				return false;
			const auto name = pbd::json::json_value::string(each.name);
			if (!pbd::json::plain_text(&name, 1, max_slot_name_bytes))
				return false;
			const auto size = each.words.size();
			if (each.stop_chord > size || each.leading_neutral > size - each.stop_chord ||
				each.trailing_neutral > size - each.stop_chord - each.leading_neutral ||
				each.frequency < pbd::practice::min_frequency || each.frequency > pbd::practice::max_frequency)
				return false;
		}
		bool in_range = true;
		defense_fields(value.playback, [&in_range](const char*, auto row, u32 low, u32 high)
			{
				in_range = in_range && static_cast<u32>(row) >= low && static_cast<u32>(row) <= high;
			});
		return in_range;
	}

	loaded<recording_set> load_set(const std::filesystem::path& root, u32 character, u32 position, const aside_function& aside)
	{
		if (!valid_set_position(character, position))
			return {load_state::absent, {}, "bad_set_position"};
		return load_file<recording_set>(set_path(root, character, position), [character](std::string_view text)
			{
				return parse_set(text, character);
			},
			recording_set{}, aside);
	}

	void recording_sets::read(const std::filesystem::path& root, const aside_function& aside)
	{
		for (u32 character = 0; character < character_count; ++character)
			for (u32 position = 0; position < recording_set_count; ++position)
			{
				auto found = load_set(root, character, position, aside);
				if (found.state == load_state::loaded)
					m_saved[{character, position}] = std::move(found.value);
				else if (found.state != load_state::absent)
					refused.push_back({set_path(root, character, position),
						"recordings/" + std::to_string(character) + "/set-" + std::to_string(position + 1) + ".json", found.error,
						found.state == load_state::set_aside});
			}
	}

	const recording_set* recording_sets::find(u32 character, u32 position) const
	{
		const auto found = m_saved.find({character, position});
		return found == m_saved.end() ? nullptr : &found->second;
	}

	bool recording_sets::pending(u32 character) const
	{
		return std::any_of(m_pending.begin(), m_pending.end(), [character](const save& each)
			{
				return each.value.content.actions.character == character;
			});
	}

	bool recording_sets::changed(const set_content& live) const
	{
		const auto character = live.actions.character;
		if (const auto kept = m_kept.find(character); kept != m_kept.end())
			return !kept->second.saved || live != kept->second.content;
		for (const auto& [key, value] : m_saved)
			if (key.first == character && value.content == live)
				return false;
		return live != set_content{empty_recordings(character), {}};
	}

	void recording_sets::begin_character(const set_content& live)
	{
		const auto character = live.actions.character;
		if (!m_kept.contains(character))
			m_kept.emplace(character, checkpoint{live, !changed(live)});
	}

	std::optional<set_content> recording_sets::select(u32 character, u32 position)
	{
		const auto* found = find(character, position);
		if (!found || pending(character))
			return {};
		m_kept[character] = {found->content, true};
		return found->content;
	}

	bool recording_sets::submit(writer& files, const std::filesystem::path& root, u32 position, set_content content, std::string saved_at, std::string name)
	{
		const auto character = content.actions.character;
		if (!valid_set_position(character, position) || pending(character) || !valid_content(content) || !valid_saved_at(saved_at) ||
			(!name.empty() && !valid_set_name(name)))
			return false;
		recording_set value{std::move(content), std::move(saved_at), std::move(name)};
		auto done = files.submit(set_path(root, character, position), [value]
			{
				return serialize_set(value);
			});
		m_pending.push_back({position, std::move(value), std::move(done)});
		return true;
	}

	std::vector<recording_sets::completion> recording_sets::poll()
	{
		std::vector<completion> out;
		for (auto it = m_pending.begin(); it != m_pending.end();)
		{
			if (it->done.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			{
				++it;
				continue;
			}
			const auto character = it->value.content.actions.character;
			const bool saved = it->done.get();
			if (saved)
			{
				m_kept[character] = {it->value.content, true};
				m_saved[{character, it->position}] = std::move(it->value);
			}
			else
				m_failed[character] = true;
			out.push_back({character, it->position, saved});
			it = m_pending.erase(it);
		}
		return out;
	}
} // namespace pbd::practice_store
