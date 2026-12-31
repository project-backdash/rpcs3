#pragma once

#include "Emu/PBD/core/display/pbd_settings_controller.h"
#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "util/types.hpp"

#include <QTimer>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>

class gs_frame;
class QEvent;
class QPointF;

namespace pbd::game_window
{
	// The in-game Settings menu (pbd::settings_menu, Emu/PBD/core/display) of a run that offers it: online sets, offline play,
	// Practice, replays and spectating. It lives on the game window's thread, where its timer reads the controller, so the menu
	// answers while the game waits or is paused.
	class settings_menu
	{
	public:
		// The menu when this run offers it, already looking for an open request; null otherwise.
		static std::unique_ptr<settings_menu> create(gs_frame& frame);
		explicit settings_menu(gs_frame& frame);
		// The choices stand even when the game closes with the menu open.
		~settings_menu();
		settings_menu(const settings_menu&) = delete;
		settings_menu& operator=(const settings_menu&) = delete;

		// Esc opens the menu, goes back a level in it and closes it.
		void escape();
		// True when the menu took this pointer event (it draws over every other PBD panel).
		bool pointer_event(QEvent* ev);
		// The volume keys. menu is null when this run offers no menu.
		static void volume_key(settings_menu* menu, int step);

	private:
		// The model the menu edits, its navigation, and what the changes file last held.
		struct state
		{
			pbd::settings_menu::model model;
			pbd::settings_menu::controller menu;
			pbd::controllers::display input_display;
			// The first open takes the session's starting values, which the changes file is compared with.
			bool started = false;
			std::uint64_t audio_revision = 0;
			// The HUD view's revision last seen (pbd_watch_view.h).
			std::uint64_t view_revision = 0;
			// Buttons still down from the read that closed the menu.
			u16 releasing = 0;
			u64 published = 0;
			u64 last_flip_ms = 0;
			// When a row came, went or changed what it does under the open menu.
			u64 rows_changed_ms = 0;
			std::optional<std::filesystem::path> changes_file = pbd::settings_menu::changes_path();
			// What the changes file holds (nothing changed yet: no file is written).
			std::string written;
			std::string menu_state_written;
			bool menu_state_failed = false; // said once in the log
			// Where Return to Launcher and Exit Game write their request (PBD_NAVIGATE_REQUEST); without it Esc opens Settings directly.
			std::optional<std::filesystem::path> navigate_file = pbd::settings_menu::navigate_path();
			// After either is chosen the launcher ends this run as its own End or Stop would. If the game still runs at
			// leave_by_ms (no launcher took the request), it closes itself as the window's close button would.
			u64 leave_by_ms = 0;
			bool shutdown_asked = false;
			// The audio outputs are listed once per open, when the settings page is first shown (tick).
			bool outputs_listed = false;
		};

		gs_frame& m_frame;
		state m_state;
		QTimer m_timer;

		bool fullscreen() const;
		void show_pointer();
		void tick();
		void grant_launcher_foreground();
		void stop_polling();
		bool suppress_for_broadcast();
		void poll_closed(const std::optional<u16>& held);
		void follow_hud_view();
		void follow_launcher();
		bool close_unanswered_leave();
		void refresh_inputs();
		void list_outputs();
		void take_values();
		void open(bool from_escape);
		void choose_leave(u32 row);
		void result(pbd::settings_menu::effect effect, std::optional<u16> held = {});
		void apply_video();
		void close(std::optional<u16> held = {});
		void navigate();
		void publish();
		void write_changes();
		void write_menu_state();
		std::optional<std::pair<float, float>> canvas_point(const QPointF& position);
		void point_in_menu(QEvent* ev);
	};
} // namespace pbd::game_window
