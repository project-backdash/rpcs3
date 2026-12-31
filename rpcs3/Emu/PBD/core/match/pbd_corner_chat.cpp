#include "Emu/PBD/core/match/pbd_corner_chat.h"

#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <algorithm>
#include <utility>

namespace pbd::corner_chat
{
	bool display_text(std::string_view value, std::string& out, std::size_t limit)
	{
		out.clear();
		if (!pbd::json::valid_utf8(value))
			return false;
		std::size_t scalars = 0;
		for (const char c : value)
		{
			const auto byte = static_cast<unsigned char>(c);
			if (byte < 0x20 || byte == 0x7f)
				return false;
			if ((byte & 0xc0) != 0x80)
				++scalars;
			if (scalars <= limit)
				out += c;
		}
		if (scalars > limit)
			out += "...";
		return true;
	}

	std::optional<message> displayable(const message& item)
	{
		if (item.id.empty() || item.id.size() > max_id_bytes || item.author.size() > max_author_bytes || item.text.size() > max_text_bytes)
			return {};
		for (const char c : item.id)
			if (static_cast<unsigned char>(c) < 0x21 || static_cast<unsigned char>(c) > 0x7e)
				return {};
		message clean{item.id, {}, {}};
		if (!display_text(item.author, clean.author, max_author_bytes) || !display_text(item.text, clean.text, shown_characters))
			return {};
		return clean;
	}

	std::optional<std::vector<message>> read_additions(const pbd::json::json_value* list, bool& left_out)
	{
		using pbd::json::json_kind;
		if (!list || list->kind != json_kind::array || list->items.size() > max_batch)
			return {};
		std::vector<message> out;
		for (const auto& item : list->items)
		{
			message read;
			bool texts = true;
			for (const auto& [key, field] : {std::pair{"messageId", &read.id}, std::pair{"authorName", &read.author}, std::pair{"text", &read.text}})
				if (const auto* value = item.find(key); value && value->kind != json_kind::null)
				{
					texts = texts && value->kind == json_kind::string;
					*field = value->text;
				}
			if (texts && displayable(read))
				out.push_back(std::move(read));
			else
				left_out = true;
		}
		return out;
	}

	void state::clear()
	{
		epoch = 0;
		++revision;
		visible = false;
		seen.clear();
		lines.clear();
	}

	bool state::apply(u64 generation, bool show, const std::vector<message>& additions, u64 now)
	{
		if (!generation || additions.size() > max_batch)
			return false;
		std::vector<message> admitted;
		admitted.reserve(additions.size());
		for (const auto& item : additions)
		{
			auto clean = displayable(item);
			if (!clean)
				return false;
			admitted.push_back(std::move(*clean));
		}
		if (epoch != generation)
		{
			clear();
			epoch = generation;
		}
		++revision;
		visible = show;
		if (!show)
		{
			lines.clear();
			return true;
		}
		for (const auto& item : admitted)
		{
			if (std::find(seen.begin(), seen.end(), item.id) != seen.end())
				continue;
			seen.push_back(item.id);
			if (seen.size() > max_seen)
				seen.pop_front();
			if (item.text.empty())
				continue;
			lines.push_back({item.author.empty() ? item.text : item.author + ": " + item.text, now, item.author, item.text});
			if (lines.size() > max_lines)
				lines.pop_front();
		}
		return true;
	}

	snapshot state::load(u64 now) const
	{
		snapshot out;
		out.generation = epoch;
		out.revision = revision;
		if (!visible)
			return out;
		for (const auto& item : lines)
		{
			const u64 age = now >= item.received ? now - item.received : 0;
			if (age >= hold_ms + fade_ms)
				continue;
			const float opacity = age <= hold_ms ? 1.f : static_cast<float>(hold_ms + fade_ms - age) / static_cast<float>(fade_ms);
			out.lines[out.count++] = {item.text, opacity, item.author, item.body};
		}
		return out;
	}

	bool publish(u64 generation, bool visible, const std::vector<message>& additions)
	{
		std::lock_guard lock(surface_mutex);
		bool applied = false;
		if (!pbd::try_optional([&]
				{
					applied = surface.apply(generation, visible, additions, steady_ms());
				}))
			return false;
		return applied;
	}

	snapshot load()
	{
		std::lock_guard lock(surface_mutex);
		return surface.load(steady_ms());
	}

	void clear()
	{
		std::lock_guard lock(surface_mutex);
		surface.clear();
	}
} // namespace pbd::corner_chat
