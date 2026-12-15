#pragma once

#include "Emu/PBD/core/match/pbd_set_channel.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Watch screen state from the launcher's watch_ui snapshots; controller presses return as pad event files and never
// reach the game.
namespace pbd::spectator_ui
{
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	using json = pbd::set_channel::json_value;

	// The game's canonical 16-bit controller word (digital1 << 8 | digital2), as the select timer and the in-game menu read it.
	namespace pad
	{
		inline constexpr u16 l2 = 0x0001, r2 = 0x0002, l1 = 0x0004, r1 = 0x0008, triangle = 0x0010, circle = 0x0020, cross = 0x0040, square = 0x0080;
		inline constexpr u16 select = 0x0100, l3 = 0x0200, r3 = 0x0400, start = 0x0800, up = 0x1000, right = 0x2000, down = 0x4000, left = 0x8000;

		// The button a prompt's glyphs name ("{circle}"); of a pair ("{l1}/{r1}") the last, so a click on Tab moves forward.
		// "{dpad:u}" is the HUD button.
		inline constexpr u16 of(std::string_view keys) noexcept
		{
			const auto open = keys.rfind('{'), close = keys.rfind('}');
			if (open == std::string_view::npos || close == std::string_view::npos || close < open)
				return 0;
			const auto name = keys.substr(open + 1, close - open - 1);
			constexpr std::array<std::pair<std::string_view, u16>, 10> names{{{"circle", circle}, {"cross", cross}, {"square", square},
				{"triangle", triangle}, {"start", start}, {"l1", l1}, {"r1", r1}, {"l2", l2}, {"r2", r2}, {"dpad:u", up}}};
			for (const auto& [glyph, bit] : names)
				if (glyph == name)
					return bit;
			return 0;
		}
	} // namespace pad

	// watch_ui limits, in bytes of UTF-8 (counts of entries where named so).
	inline constexpr std::size_t max_tabs = 4, max_lines = 8, max_profile_lines = 4;
	inline constexpr std::size_t tab_bytes = 16, to_bytes = 48, author_bytes = 16, line_bytes = 160;
	inline constexpr std::size_t name_bytes = 16, profile_line_bytes = 48, preview_id_bytes = 64, language_bytes = 16, region_bytes = 32;
	inline constexpr u32 max_unread = 99, max_first_to = 10;
	// Preview lifetime starts when the watcher UI first becomes visible, fading over the last fade_ms.
	inline constexpr u64 preview_ms = 6000, fade_ms = 1000;

	struct line
	{
		std::string author, text;
		bool system = false; // a lobby line (a result, someone joined): drawn without an author, in the secondary ink
		bool operator==(const line&) const = default;
	};

	struct chat_panel
	{
		std::vector<std::string> tabs; // "All", "Lobby", "Direct"; L1/R1 change them (the launcher redraws the panel)
		u32 tab = 0;
		std::string to;          // "To: Lobby"
		std::vector<line> lines; // the newest last
		bool operator==(const chat_panel&) const = default;
	};

	struct preview
	{
		std::string id, author, text;
		bool operator==(const preview&) const = default;
	};

	// The watcher's own turn in the lobby: the launcher's line (the seconds left to join and what Start does), drawn under
	// YOUR TURN.
	struct turn_notice
	{
		std::string id, text;
		bool operator==(const turn_notice&) const = default;
	};

	struct profile
	{
		std::string name;
		std::vector<std::string> lines; // "EN · N. America", "Tonight: 3 sets, 2 won", "Last played: Fighter A"
		bool operator==(const profile&) const = default;
	};

	struct origin
	{
		std::string language, region;
		bool operator==(const origin&) const = default;
	};

	// The launcher's watch_ui control: the watcher's whole screen. Each one replaces the previous one; revision only grows.
	struct state
	{
		u64 revision = 0;
		bool bar = false; // the button bar (shown from a game's first fight, hidden in its intros)
		u32 first_to = 0; // the set's length for the score line and the VS cards; 0 draws no score line
		u32 unread = 0;   // chat lines the watcher has not seen: the badge on Chat
		// The tournament score strip over the life bars (the optional "scoreStrip"; strip_shown says when it shows).
		bool score_strip = false;
		std::optional<preview> new_line;
		// The launcher's own word on the watch (the optional "notice", {"id","text"}): how far behind live it runs and that
		// Start skips there, or that it is skipping. Shown in every view, unlike the chat preview.
		std::optional<turn_notice> notice;
		// The watcher's own turn in the lobby (the optional "turn"; turn_shown says when it shows).
		std::optional<turn_notice> turn;
		std::optional<chat_panel> chat;                 // open over the match while present
		std::optional<std::array<profile, 2>> profiles; // left, right
		std::optional<std::array<origin, 2>> cards;     // the VS cards' language and region, left and right
		bool operator==(const state&) const = default;
	};

	namespace detail
	{
		using pbd::set_channel::json_kind;
		inline bool text(const json* value, std::size_t min, std::size_t max, std::string& out)
		{
			if (!pbd::set_channel::detail::plain_text(value, min, max))
				return false;
			out = value->text;
			return true;
		}
		inline bool absent(const json* value)
		{
			return !value || value->kind == json_kind::null;
		}
		// The launcher's name for a preview or a turn: printable ASCII without spaces, 1..preview_id_bytes.
		inline bool line_id(const json* value, std::string& out)
		{
			if (!pbd::set_channel::detail::identifier(value) || value->text.size() > preview_id_bytes)
				return false;
			out = value->text;
			return true;
		}
		inline bool texts(const json* value, std::size_t count, std::size_t min, std::size_t max, std::vector<std::string>& out)
		{
			if (!value || value->kind != json_kind::array || value->items.size() > count)
				return false;
			out.clear();
			for (const auto& item : value->items)
			{
				std::string entry;
				if (!text(&item, min, max, entry))
					return false;
				out.push_back(std::move(entry));
			}
			return true;
		}
		inline bool chat(const json& value, chat_panel& out)
		{
			if (value.kind != json_kind::object)
				return false;
			if (const auto* tabs = value.find("tabs"); !absent(tabs) && !texts(tabs, max_tabs, 1, tab_bytes, out.tabs))
				return false;
			if (const auto* tab = value.find("tab"); !absent(tab) &&
													 (!pbd::set_channel::detail::number32(tab, 0, static_cast<u32>(max_tabs - 1), out.tab) || out.tab >= std::max<std::size_t>(out.tabs.size(), 1)))
				return false;
			if (const auto* to = value.find("to"); !absent(to) && !text(to, 0, to_bytes, out.to))
				return false;
			if (const auto* lines = value.find("lines"); !absent(lines))
			{
				if (lines->kind != json_kind::array || lines->items.size() > max_lines)
					return false;
				for (const auto& item : lines->items)
				{
					line entry;
					if (item.kind != json_kind::object || !text(item.find("text"), 1, line_bytes, entry.text))
						return false;
					if (const auto* author = item.find("author"); !absent(author) && !text(author, 0, author_bytes, entry.author))
						return false;
					if (const auto* system = item.find("system"); !absent(system) && !pbd::set_channel::detail::boolean(system, entry.system))
						return false;
					out.lines.push_back(std::move(entry));
				}
			}
			return true;
		}
		inline bool side_pair(const json* value, auto&& read_side)
		{
			if (!value || value->kind != json_kind::object)
				return false;
			const auto* left = value->find("left");
			const auto* right = value->find("right");
			return left && right && left->kind == json_kind::object && right->kind == json_kind::object && read_side(*left, 0) && read_side(*right, 1);
		}
	} // namespace detail

	// Parses one watch_ui control. The revision must grow; any malformed field refuses the whole control.
	inline pbd::set_channel::result<state> parse(const json& root, u64 previous_revision)
	{
		using pbd::set_channel::detail::boolean;
		using pbd::set_channel::detail::number;
		using pbd::set_channel::detail::number32;
		state out;
		if (root.kind != pbd::set_channel::json_kind::object || !number(root.find("revision"), previous_revision + 1, pbd::set_channel::max_safe_integer, out.revision) ||
			!boolean(root.find("bar"), out.bar) || !number32(root.find("firstTo"), 0, max_first_to, out.first_to) ||
			!number32(root.find("unread"), 0, max_unread, out.unread))
			return {{}, "watch_ui_invalid"};
		if (const auto* item = root.find("scoreStrip"); !detail::absent(item) && !boolean(item, out.score_strip))
			return {{}, "watch_ui_invalid"};
		if (const auto* item = root.find("preview"); !detail::absent(item))
		{
			preview shown;
			if (item->kind != pbd::set_channel::json_kind::object || !detail::line_id(item->find("id"), shown.id) ||
				!detail::text(item->find("text"), 1, line_bytes, shown.text))
				return {{}, "watch_ui_invalid"};
			if (const auto* author = item->find("author"); !detail::absent(author) && !detail::text(author, 0, author_bytes, shown.author))
				return {{}, "watch_ui_invalid"};
			out.new_line = std::move(shown);
		}
		for (const auto& [field, slot] : {std::pair{"turn", &out.turn}, std::pair{"notice", &out.notice}})
			if (const auto* item = root.find(field); !detail::absent(item))
			{
				turn_notice shown;
				if (item->kind != pbd::set_channel::json_kind::object || !detail::line_id(item->find("id"), shown.id) ||
					!detail::text(item->find("text"), 1, line_bytes, shown.text))
					return {{}, "watch_ui_invalid"};
				*slot = std::move(shown);
			}
		if (const auto* item = root.find("chat"); !detail::absent(item))
		{
			chat_panel panel;
			if (!detail::chat(*item, panel))
				return {{}, "watch_ui_invalid"};
			out.chat = std::move(panel);
		}
		if (const auto* item = root.find("profiles"); !detail::absent(item))
		{
			std::array<profile, 2> pair{};
			if (!detail::side_pair(item, [&](const json& side, std::size_t index)
					{
						return detail::text(side.find("name"), 1, name_bytes, pair[index].name) &&
				               (detail::absent(side.find("lines")) || detail::texts(side.find("lines"), max_profile_lines, 0, profile_line_bytes, pair[index].lines));
					}))
				return {{}, "watch_ui_invalid"};
			out.profiles = std::move(pair);
		}
		if (const auto* item = root.find("cards"); !detail::absent(item))
		{
			std::array<origin, 2> pair{};
			if (!detail::side_pair(item, [&](const json& side, std::size_t index)
					{
						return detail::text(side.find("language"), 0, language_bytes, pair[index].language) &&
				               detail::text(side.find("region"), 0, region_bytes, pair[index].region);
					}))
				return {{}, "watch_ui_invalid"};
			out.cards = std::move(pair);
		}
		return {std::move(out), {}};
	}

	// A fight first appears at the VS fight phase of a battle scene. The screen stays up through later phases of that game.
	inline constexpr u32 vs_fight_phase = 5;
	inline bool fight_on_screen(u32 scene, u32 pending) noexcept
	{
		return pbd::supported_game::battle_scene(scene) && pending == vs_fight_phase;
	}

	// Whether the tournament score strip shows: asked for, cover down and the watch healthy.
	inline bool strip_shown(const state* ui, bool covered, bool healthy) noexcept
	{
		return ui && ui->score_strip && ui->first_to && !covered && healthy;
	}

	// Whether the watcher's own lobby turn shows: given by the launcher and the watch healthy, over any screen.
	inline bool turn_shown(const state* ui, bool healthy) noexcept
	{
		return ui && ui->turn && healthy;
	}

	// Start requests local fast playback; it never enters either virtual game port. View, the HUD button, is applied in the
	// game itself and never reported.
	enum class button : std::uint8_t
	{
		circle,
		square,
		triangle,
		l1,
		r1,
		cross,
		start,
		view
	};

	inline std::string_view button_name(button which)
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

	struct press
	{
		button which = button::circle;
		bool chat_open = false; // a chat panel was open (Circle then ends the chat instead of watching)
		bool operator==(const press&) const = default;
	};

	// Only new presses count. Circle and Start still work during intros. Cross answers a visible turn, including over the cover.
	// The first read and reads claimed by the settings menu follow held buttons without reporting a press.
	class pad_reader
	{
		u16 m_previous = 0;
		bool m_hud = false, m_primed = false;

	public:
		// Presses come back in a fixed order; Circle precedes Start when both are pressed together.
		// `menu`: the in-game menu holds the controller; the read reports nothing and moves nothing.
		// `hud`: the HUD button is held. It is D-pad Up alone: `word` folds the left stick into its directions.
		// `uncovered`: the game is on screen outside a broadcast, the only time the view can change (from before the first
		// fight on, and with the chat open).
		std::vector<press> read(u16 word, const state* ui, bool shown, bool menu = false, bool hud = false, bool uncovered = false)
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
			const bool chat = ui && ui->chat;
			if (hud && !m_hud && uncovered)
				out.push_back({button::view, chat});
			m_hud = hud;
			if (!shown)
			{
				if (down & pad::circle)
					out.push_back({button::circle, chat});
				if (down & pad::start)
					out.push_back({button::start, chat});
			}
			else
			{
				static constexpr std::array<std::pair<u16, button>, 6> order{{{pad::circle, button::circle}, {pad::start, button::start}, {pad::square, button::square},
					{pad::triangle, button::triangle}, {pad::l1, button::l1}, {pad::r1, button::r1}}};
				for (const auto& [bit, which] : order)
					if (down & bit)
						out.push_back({which, chat});
			}
			// A fresh Square opens chat and owns the sample when the chat button is visible.
			if (turn_shown(ui, true) && (down & pad::cross) && !(shown && !chat && (down & pad::square)))
				out.push_back({button::cross, chat});
			return out;
		}
	};

	// What the watcher's overlay draws, composed by the spectator channel from the launcher's watch_ui, its presentation control
	// and the watched game's phase.
	struct view
	{
		u64 generation = 0;
		bool present = false; // a watch_ui arrived: this screen replaces the older status band
		bool shown = false;   // the game has reached its first fight and is exposed, healthy and outside broadcasts
		bool strip = false;   // the tournament score strip (strip_shown)
		bool bar = false;
		u32 game = 0, first_to = 0, left_score = 0, right_score = 0;
		std::string left_name, right_name;
		u32 unread = 0;
		std::optional<preview> new_line;
		u64 new_line_since_ms = 0; // host steady milliseconds when this preview first showed (0 until it has)
		// The launcher's notice, timed as the preview is.
		std::optional<turn_notice> notice;
		u64 notice_since_ms = 0;
		// The watcher's own turn in the lobby while it shows (turn_shown).
		std::optional<turn_notice> turn;
		std::optional<chat_panel> chat;
		std::optional<std::array<profile, 2>> profiles;
		bool operator==(const view&) const = default;
	};

	// The score strip's data from the view: the names, and the score with the set's length.
	inline pbd::watch_view::strip strip_of(const view& shown)
	{
		return {shown.left_name, shown.right_name, shown.first_to, shown.left_score, shown.right_score};
	}

	// One group of the button bar: the glyph tokens, the label, and a count drawn beside it (0: none).
	struct bar_item
	{
		std::string keys, label;
		u32 badge = 0;
		bool operator==(const bar_item&) const = default;
	};

	// The open chat has its own controls. Otherwise the watcher can stop, open chat or change the view.
	inline std::vector<bar_item> bar_items(const view& shown)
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

	// What the watcher's screen draws in a view (pbd_watch_view.h), once the cover is down. The strip, and the older
	// launchers' status band in its place, are Overlay; the bar on its scrim, the chat preview, the profiles and Analyze's
	// input history are Controls. An open chat keeps its panel and its own bar in every view, and the notice and a turn
	// always show. While the controls are hidden and the chat is closed the picture itself brings them back.
	struct screen_parts
	{
		bool strip = false, status = false;
		bool bar = false, preview = false, profiles = false, history = false;
		bool chat = false, notice = false, turn = false;
		bool picture = false;
		bool operator==(const screen_parts&) const = default;
	};
	// `analyze`: Analyze's input history has frames to show; `broadcast`: the launcher shapes the screen itself.
	inline screen_parts parts(const view& shown, pbd::watch_view::view v, bool analyze, bool broadcast)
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
		p.profiles = screen && controls && !shown.chat && shown.profiles.has_value();
		p.history = analyze && controls;
		p.notice = shown.present && !broadcast && shown.notice.has_value() && !shown.turn;
		p.turn = shown.turn.has_value();
		p.picture = !broadcast && !controls && !p.chat;
		return p;
	}

	// The preview's opacity at host time now_ms: full, then a fade over the last fade_ms, then gone.
	inline float preview_opacity(u64 since_ms, u64 now_ms) noexcept
	{
		const u64 age = now_ms > since_ms ? now_ms - since_ms : 0;
		if (age >= preview_ms)
			return 0.f;
		if (age + fade_ms <= preview_ms)
			return 1.f;
		return static_cast<float>(preview_ms - age) / static_cast<float>(fade_ms);
	}

	inline u64 steady_ms() noexcept
	{
		return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}

	// The spectator session publishes the view; the overlay reads it on the render thread. The revision moves only when a
	// drawn value changes.
	struct publication
	{
		std::mutex mutex;
		view value;
		std::atomic<u64> revision{0};
	};
	namespace detail
	{
		inline publication published;
	}

	inline void publish(u64 generation, view value)
	{
		value.generation = generation;
		std::lock_guard lock(detail::published.mutex);
		if (detail::published.value == value)
			return;
		detail::published.value = std::move(value);
		detail::published.revision.fetch_add(1, std::memory_order_release);
	}
	inline u64 revision()
	{
		return detail::published.revision.load(std::memory_order_acquire);
	}
	// The view of emulation `generation`; another emulation's view is never drawn.
	inline view load(u64 generation)
	{
		std::lock_guard lock(detail::published.mutex);
		return detail::published.value.generation == generation ? detail::published.value : view{};
	}
	// Whether the view of emulation `generation` draws the watcher's turn, read without copying the view.
	inline bool turn_published(u64 generation)
	{
		std::lock_guard lock(detail::published.mutex);
		return detail::published.value.generation == generation && detail::published.value.turn.has_value();
	}
} // namespace pbd::spectator_ui
