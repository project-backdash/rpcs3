#pragma once

// The values of the in-game Settings menu and the rules for them: its rows, their choices and when a change takes effect.
// The game window's thread owns them. Beside this file, all named pbd_settings_: _controller (navigation), _layout (where the
// rows are), _view (what is drawn, in words), _launcher (what is told to the launcher and heard from it), _signals (the flags
// between the threads) and _run (the kind of run).

#include "Emu/PBD/core/display/pbd_match_indicator_view.h"
#include "Emu/PBD/core/display/pbd_online_strip.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::settings_menu
{
	// Windows' default output: the game follows whatever device Windows uses.
	inline constexpr std::string_view default_audio_output = "@@@default@@@";
#ifdef _WIN32
	inline constexpr std::string_view default_audio_label = "Windows default";
#else
	inline constexpr std::string_view default_audio_label = "System default";
#endif

	enum class row : std::uint32_t
	{
		volume,
		resolution,
		window,
		vsync,
		audio_output,
		display,
		controls,
		close,
		combo_counter,
		punish,
		counter_hit,
		// The challenge list's row is on the top level, not on the settings page.
		online_strip
	};
	// The settings page's rows: those before the challenge list's.
	inline constexpr std::uint32_t row_count = static_cast<std::uint32_t>(row::online_strip);
	// The Controls page, laid out as the launcher's Button Layout: the controller as the panel's header, the game's
	// actions (assignments 1 to 15, so a row's index is its assignment's) in one column, then Reset to default and Back.
	inline constexpr std::uint32_t controls_count = 18, controls_reset = 16, controls_back = 17;
	// The top level's rows: those that stay in the game, then the two that end this run. The recording row shows only where
	// clips can record on this PC (shown_entries), and says Stop recording while a recording runs (entry_label). An online
	// set also has Settings, limited to the local indicators.
	enum class entry : std::uint32_t
	{
		delay,
		resume,
		controls,
		settings,
		record,
		online_strip,
		launcher,
		quit
	};
	inline constexpr std::uint32_t entry_count = 8;
	// When a change takes effect: volume at once, video rows together when the menu closes, device and monitor at the
	// next session.
	enum class timing : std::uint8_t
	{
		now,
		on_close,
		next_session,
		none
	};
	inline constexpr timing when(row r) noexcept
	{
		switch (r)
		{
		case row::combo_counter:
		case row::punish:
		case row::counter_hit:
		case row::online_strip:
		case row::volume: return timing::now;
		case row::resolution:
		case row::window:
		case row::vsync: return timing::on_close;
		case row::audio_output:
		case row::display: return timing::next_session;
		case row::controls:
		case row::close: break;
		}
		return timing::none;
	}

	// The launcher's render sizes, as a percentage of the 1920 x 1080 game.
	inline constexpr std::array<std::uint32_t, 5> resolution_scales{50, 67, 100, 133, 200};
	inline constexpr int volume_step = 5;
	// A dropdown fits the panel's list area at 30 units per option.
	inline constexpr std::size_t max_options = 14;

	struct option
	{
		std::string id;
		std::string label;
	};

	const std::vector<option>& online_strip_options();

	struct values
	{
		std::string online_strip{pbd::online_strip::default_choice};
		int volume = 100; // 0..100, the launcher's range
		std::uint32_t resolution = 100;
		bool fullscreen = true;
		bool vsync = false;
		match_indicators::choices indicators;
		std::string audio_output{default_audio_output};
		// "monitor:<identity>" as the launcher's display probe stores it; empty when the window's monitor is unknown.
		std::string display;
		pbd::controllers::settings::values input;
	};

	// The settings that a changes file of this run held once. Every later file holds them too, also when they are back at their
	// start value: the launcher has saved the other value meanwhile.
	struct sent_settings
	{
		std::bitset<row_count> rows;
		std::bitset<pbd::controllers::settings::button_slots.size()> buttons;
		bool controller = false;
	};

	struct model
	{
		bool audio_muted = false;
		std::uint64_t audio_revision = 0;
		std::uint32_t strip_revision = 0;
		// What this session started with: the changes file holds only what differs from it, and what it held before (sent).
		values start;
		sent_settings sent;
		// What is in effect now: a video row the player changed stays pending until the menu closes.
		values applied;
		// The menu's choices.
		values current;
		// The launcher's Borderless draws through the same fullscreen window without exclusive mode, which cannot change while the
		// game runs. Fullscreen keeps that name and that saved value.
		bool borderless = false;
		// Windows' default output first.
		std::vector<option> audio_outputs;
		std::vector<option> displays;
		std::vector<pbd::controllers::settings::device> controllers;
		// Once edited, even the session starting choice must be sent: the launcher saves each change while the menu is open.
		bool strip_edited = false;
		// The replay and spectating HUD's view (pbd_watch_view.h) once the player changed it in this run, sent in every later
		// file even when it is back at its start value; empty until then.
		std::string watch_view;
		bool practice = false;
		bool online = false;
		// Clips can record on this PC (its hardware video encoder is ready), and a recording runs now (set_clips).
		bool clips = false;
		bool recording = false;
		// This seat's input delay in an online set (set_delay_board): the row shows while the seat can change it or the set
		// locks it, with the value a change is heading to.
		struct delay_row
		{
			bool shown = false, locked = false;
			std::uint32_t value = 0, floor = 0, side = 0;
			bool operator==(const delay_row&) const = default;
		};
		delay_row delay;
	};

	// The game's delay board as the menu shows it. A value the menu just asked for stands until the game has taken it, so the
	// row never flicks back.
	bool set_delay_board(model& m, const pbd::set_delay::board_view& board, bool asking) noexcept;

	// Left/Right on Input Delay: one frame, between the floor and the largest delay.
	bool step_delay(model& m, bool forward) noexcept;

	// The HUD view the player chose in this run, for the changes file. True when the model changed.
	bool note_watch_view(model& m, std::string_view view);

	// Clips' state as the window last read it; true when the top level's rows or the recording row's words change.
	bool set_clips(model& m, bool available, bool recording) noexcept;

	// Keep Practice's original page. An online set offers only local indicators on this page.
	inline constexpr std::array practice_rows{row::volume, row::resolution, row::window, row::vsync, row::audio_output, row::display, row::controls, row::close};
	inline constexpr std::array match_rows{row::volume, row::resolution, row::window, row::vsync, row::audio_output, row::display,
		row::combo_counter, row::punish, row::counter_hit, row::controls, row::close};
	inline constexpr std::array online_rows{row::combo_counter, row::punish, row::counter_hit, row::close};

	inline std::span<const row> settings_rows(const model& m) noexcept
	{
		if (m.practice)
			return practice_rows;
		if (m.online)
			return online_rows;
		return match_rows;
	}
	constexpr bool indicator_row(row r) noexcept
	{
		return r == row::combo_counter || r == row::punish || r == row::counter_hit;
	}

	// Recording requires clips. The challenge list belongs to Practice.
	inline bool shows(const model& m, entry e) noexcept
	{
		if (e == entry::delay)
			return m.delay.shown;
		if (m.online)
			return e == entry::resume || e == entry::controls || e == entry::settings;
		return e != entry::controls && (e != entry::record || m.clips) && (e != entry::online_strip || m.practice);
	}

	// A locked Input Delay row stays in view, but the focus passes over it.
	inline bool focusable(const model& m, entry e) noexcept
	{
		return shows(m, e) && !(e == entry::delay && m.delay.locked);
	}

	// The top level's rows as shown, in order.
	std::vector<entry> shown_entries(const model& m);

	// The choices a value row offers, in menu order.
	std::vector<option> options(const model& m, row r);

	std::string chosen_id(const values& v, row r);

	bool same_choice(const values& a, const values& b, row r);

	// The option `v` holds, or the list's size when it is not listed (a render scale the launcher does not offer, an unplugged
	// device, a monitor that went away).
	std::uint32_t chosen_index(const model& m, const values& v, row r);

	void choose(model& m, row r, const option& o);

	inline bool toggle_window_on_close(const model& m, bool fullscreen) noexcept
	{
		return m.current.fullscreen != m.applied.fullscreen && m.current.fullscreen != fullscreen;
	}

	// A row waiting to take effect: a video row until the menu closes, the device and the monitor until the next session.
	bool pending(const model& m, row r);
} // namespace pbd::settings_menu
