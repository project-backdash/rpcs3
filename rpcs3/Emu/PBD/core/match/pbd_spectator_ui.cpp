#include "Emu/PBD/core/match/pbd_spectator_ui.h"
#include "Emu/PBD/core/match/pbd_drawn_value.h"

#include <algorithm>

namespace pbd::spectator_ui
{
	namespace
	{
		using pbd::json::json_kind;

		bool text(const json* value, std::size_t min, std::size_t max, std::string& out)
		{
			if (!pbd::json::plain_text(value, min, max))
				return false;
			out = value->text;
			return true;
		}

		bool absent(const json* value)
		{
			return !value || value->kind == json_kind::null;
		}

		// The launcher's name for a preview or a turn: printable ASCII without spaces, 1..preview_id_bytes.
		bool line_id(const json* value, std::string& out)
		{
			if (!pbd::json::identifier(value) || value->text.size() > preview_id_bytes)
				return false;
			out = value->text;
			return true;
		}

		bool line_with_id(const json& value, turn_notice& out)
		{
			return line_id(value.find("id"), out.id) && text(value.find("text"), 1, line_bytes, out.text);
		}

		bool read_preview(const json& value, preview& out)
		{
			const auto* author = value.find("author");
			return line_id(value.find("id"), out.id) && text(value.find("text"), 1, line_bytes, out.text) &&
			       (absent(author) || text(author, 0, author_bytes, out.author));
		}

		bool chat_line(const json& value, line& out)
		{
			const auto *author = value.find("author"), *system = value.find("system");
			return text(value.find("text"), 1, line_bytes, out.text) && (absent(author) || text(author, 0, author_bytes, out.author)) &&
			       (absent(system) || pbd::json::boolean(system, out.system));
		}

		bool chat_tabs(const json& value, std::vector<std::string>& out)
		{
			if (value.kind != json_kind::array || value.items.size() > max_tabs)
				return false;
			std::vector<std::string> tabs(value.items.size());
			for (std::size_t i = 0; i < tabs.size(); ++i)
				if (!text(&value.items[i], 1, tab_bytes, tabs[i]))
					return false;
			out = std::move(tabs);
			return true;
		}

		// The panel stays open whatever is in it: Circle ends the chat only while the panel is up.
		chat_panel read_chat(const json& value, const char*& left_out)
		{
			chat_panel out;
			if (const auto* tabs = value.find("tabs"); !absent(tabs) && !chat_tabs(*tabs, out.tabs))
				left_out = "chat tab";
			if (const auto* tab = value.find("tab"); !absent(tab))
			{
				const std::size_t count = std::max<std::size_t>(out.tabs.size(), 1);
				if (!pbd::json::number32(tab, 0, static_cast<u32>(count - 1), out.tab))
					left_out = "chat tab";
			}
			if (const auto* to = value.find("to"); !absent(to) && !text(to, 0, to_bytes, out.to))
				left_out = "chat recipient";
			const auto* lines = value.find("lines");
			if (absent(lines))
				return out;
			if (lines->kind != json_kind::array || lines->items.size() > max_lines)
			{
				left_out = "chat log";
				return out;
			}
			for (const auto& item : lines->items)
			{
				line entry;
				if (chat_line(item, entry))
					out.lines.push_back(std::move(entry));
				else
					left_out = "chat line";
			}
			return out;
		}

		drawn_value<view> published;
	} // namespace

	pbd::json::result<state> parse(const json& root, u64 previous_revision)
	{
		using pbd::json::boolean;
		using pbd::json::number;
		using pbd::json::number32;
		state out;
		if (root.kind != json_kind::object || !number(root.find("revision"), previous_revision + 1, pbd::json::max_safe_integer, out.revision) ||
			!boolean(root.find("bar"), out.bar) || !number32(root.find("firstTo"), 0, max_first_to, out.first_to) ||
			!number32(root.find("unread"), 0, max_unread, out.unread))
			return {{}, "watch_ui_invalid"};
		if (const auto* item = root.find("scoreStrip"); !absent(item) && !boolean(item, out.score_strip))
			return {{}, "watch_ui_invalid"};
		if (const auto* item = root.find("preview"); !absent(item))
		{
			if (preview shown; read_preview(*item, shown))
				out.new_line = std::move(shown);
			else
				out.left_out = "chat line";
		}
		for (const auto& [field, slot] : {std::pair{"turn", &out.turn}, std::pair{"notice", &out.notice}})
			if (const auto* item = root.find(field); !absent(item))
			{
				if (turn_notice shown; line_with_id(*item, shown))
					*slot = std::move(shown);
				else
					out.left_out = field;
			}
		if (const auto* item = root.find("chat"); !absent(item))
		{
			if (item->kind == json_kind::object)
				out.chat = read_chat(*item, out.left_out);
			else
				out.left_out = "chat panel";
		}
		return {std::move(out), {}};
	}

	std::string_view button_name(button which)
	{
		switch (which)
		{
		case button::circle: return "circle";
		case button::square: return "square";
		case button::triangle: return "triangle";
		case button::l1: return "l1";
		case button::r1: return "r1";
		case button::cross: return "cross";
		case button::start: return "start";
		case button::view: return "view";
		}
		return "circle";
	}

	std::vector<press> pad_reader::read(u16 word, const state* ui, bool shown, bool menu, bool hud, bool uncovered)
	{
		std::vector<press> out;
		if (!m_primed || menu)
		{
			m_primed = true;
			m_previous = word;
			m_hud = hud;
			return out;
		}
		const u16 down = static_cast<u16>(word & ~m_previous);
		m_previous = word;
		const bool chat = ui && ui->chat, hud_opened = hud && !m_hud && uncovered;
		m_hud = hud;
		if (!down && !hud_opened)
			return out;
		out.reserve(8); // Each button at most once.
		if (hud_opened)
			out.push_back({button::view, chat});
		if (!shown)
		{
			if (down & pad_bits::circle)
				out.push_back({button::circle, chat});
			if (down & pad_bits::start)
				out.push_back({button::start, chat});
		}
		else
		{
			static constexpr std::array<std::pair<u16, button>, 6> order{{{pad_bits::circle, button::circle}, {pad_bits::start, button::start},
				{pad_bits::square, button::square}, {pad_bits::triangle, button::triangle}, {pad_bits::l1, button::l1}, {pad_bits::r1, button::r1}}};
			for (const auto& [bit, which] : order)
				if (down & bit)
					out.push_back({which, chat});
		}
		// A fresh Square opens chat and owns the sample when the chat button is visible.
		if (turn_shown(ui, true) && (down & pad_bits::cross) && !(shown && !chat && (down & pad_bits::square)))
			out.push_back({button::cross, chat});
		return out;
	}

	std::vector<bar_item> bar_items(const view& shown)
	{
		if (shown.chat)
		{
			std::vector<bar_item> out{{"{circle}", "End Chat", 0}};
			if (shown.chat->tabs.size() > 1)
				out.push_back({"{l1}/{r1}", "Tab", 0});
			return out;
		}
		return {{"{circle}", "Stop Watching", 0}, {"{square}", "Chat", shown.unread}, {"{dpad:u}", "HUD", 0}};
	}

	screen_parts parts(const view& shown, pbd::watch_view::view v, bool analyze, bool broadcast)
	{
		namespace hud = pbd::watch_view;
		screen_parts p;
		const auto seen = hud::effective(v, hud::applies(false, true, broadcast));
		const bool overlay = hud::overlay_on(seen), controls = hud::controls_on(seen);
		const bool screen = shown.present && shown.shown && !broadcast;
		p.strip = shown.present && shown.strip && overlay;
		p.status = !shown.present && !broadcast && overlay;
		p.chat = screen && shown.chat.has_value();
		p.bar = screen && (controls || p.chat);
		p.preview = screen && controls && !shown.chat;
		p.history = analyze && controls;
		p.notice = shown.present && !broadcast && shown.notice.has_value() && !shown.turn;
		p.turn = shown.turn.has_value();
		p.picture = !broadcast && !controls && !p.chat;
		return p;
	}

	void publish(u64 generation, view value)
	{
		published.publish(generation, std::move(value));
	}

	u64 revision()
	{
		return published.revision();
	}

	view load(u64 generation)
	{
		return published.read([generation](const view& shown)
			{
				return shown.generation == generation ? shown : view{};
			});
	}

	bool turn_published(u64 generation)
	{
		return published.read([generation](const view& shown)
			{
				return shown.generation == generation && shown.turn.has_value();
			});
	}
} // namespace pbd::spectator_ui
