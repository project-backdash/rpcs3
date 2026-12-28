#pragma once

#include "Emu/PBD/core/match/pbd_player_name.h"
#include "Emu/PBD/core/match/pbd_set_length.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <array>
#include <cstdint>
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
	using json = pbd::json::json_value;

	// The button a prompt's glyphs name ("{circle}"); of a pair ("{l1}/{r1}") the last, so a click on Tab moves forward.
	// "{dpad:u}" is the HUD button.
	inline constexpr u16 prompt_button(std::string_view keys) noexcept
	{
		const auto open = keys.rfind('{'), close = keys.rfind('}');
		if (open == std::string_view::npos || close == std::string_view::npos || close < open)
			return 0;
		const auto name = keys.substr(open + 1, close - open - 1);
		constexpr std::array<std::pair<std::string_view, u16>, 10> names{{{"circle", pad_bits::circle}, {"cross", pad_bits::cross},
			{"square", pad_bits::square}, {"triangle", pad_bits::triangle}, {"start", pad_bits::start}, {"l1", pad_bits::l1},
			{"r1", pad_bits::r1}, {"l2", pad_bits::l2}, {"r2", pad_bits::r2}, {"dpad:u", pad_bits::up}}};
		for (const auto& [glyph, bit] : names)
			if (glyph == name)
				return bit;
		return 0;
	}

	// watch_ui limits, in bytes of UTF-8 (counts of entries where named so).
	inline constexpr std::size_t max_tabs = 4, max_lines = 8;
	inline constexpr std::size_t tab_bytes = 16, to_bytes = 48, author_bytes = pbd::player_name::max_bytes, line_bytes = 160;
	inline constexpr std::size_t preview_id_bytes = 64;
	inline constexpr u32 max_unread = 99;
	using set_length::max_first_to;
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
		std::optional<chat_panel> chat; // open over the match while present
		const char* left_out = nullptr; // what of this control cannot be shown and is not here, in words for the log
	};

	// Parses one watch_ui control. The revision must grow, and the switches and counts must be right. A text that cannot be
	// shown never refuses the control: players type some of them, so it is left out and the rest shows.
	pbd::json::result<state> parse(const json& root, u64 previous_revision);

	// A fight first appears at the VS fight phase of a battle scene. The screen stays up through later phases of that game.
	inline bool fight_on_screen(u32 scene, u32 pending) noexcept
	{
		return pbd::supported_game::battle_scene(scene) && pending == pbd::supported_game::battle_phase::fight;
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

	std::string_view button_name(button which);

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
		std::vector<press> read(u16 word, const state* ui, bool shown, bool menu = false, bool hud = false, bool uncovered = false);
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
	std::vector<bar_item> bar_items(const view& shown);

	// What the watcher's screen draws in a view (pbd_watch_view.h), once the cover is down. The strip, and the older
	// launchers' status band in its place, are Overlay; the bar on its scrim, the chat preview and Analyze's input history
	// are Controls. An open chat keeps its panel and its own bar in every view, and the notice and a turn always show.
	// While the controls are hidden and the chat is closed the picture itself brings them back.
	struct screen_parts
	{
		bool strip = false, status = false;
		bool bar = false, preview = false, history = false;
		bool chat = false, notice = false, turn = false;
		bool picture = false;
		bool operator==(const screen_parts&) const = default;
	};
	// `analyze`: Analyze's input history has frames to show; `broadcast`: the launcher shapes the screen itself.
	screen_parts parts(const view& shown, pbd::watch_view::view v, bool analyze, bool broadcast);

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

	// The spectator session publishes the view; the overlay reads it on the render thread. The revision moves only when a
	// drawn value changes.
	void publish(u64 generation, view value);
	u64 revision();
	// The view of emulation `generation`; another emulation's view is never drawn.
	view load(u64 generation);
	// Whether the view of emulation `generation` draws the watcher's turn, read without copying the view.
	bool turn_published(u64 generation);
} // namespace pbd::spectator_ui
