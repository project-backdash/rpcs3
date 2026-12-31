#include "stdafx.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/platform/display/pbd_clip_controls.h"
#include "Emu/PBD/platform/display/pbd_settings_input.h"
#include "rpcs3qt/pbd_game_window_settings.h"
#include "rpcs3qt/pbd_game_window.h"
#include "rpcs3qt/pbd_clips_controller.h"
#include "rpcs3qt/pbd_game_host.h"
#include "rpcs3qt/pbd_settings_devices.h"
#include "rpcs3qt/gs_frame.h"
#include "Emu/PBD/core/display/pbd_overlay_fit.h"
#include "Emu/PBD/core/display/pbd_settings_run.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/display/pbd_settings_view.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include "Utilities/File.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include "Emu/localized_string.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/match/pbd_spectator_presentation.h"
#include "Emu/PBD/core/practice/pbd_practice_mouse.h"
#include "Emu/PBD/emulator/input/pbd_pad_words.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/RSX/Overlays/overlay_message.h"
#include "Emu/RSX/Utils/rsx_utils.h"

#include <QEnterEvent>
#include <QMouseEvent>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

LOG_CHANNEL(gui_log, "GUI");

namespace pbd::game_window
{
	namespace
	{
		// Spectator game ports stay neutral; its menu reads the watcher's own controller instead.
		std::optional<u16> pbd_menu_pad_word_try() noexcept
		{
			if (pbd::controllers::settings::active().load(std::memory_order_acquire))
				return pbd::controllers::settings::menu_word().load(std::memory_order_acquire);
			std::optional<u16> word = pbd_local_pad_word_try();
			if (word)
				*word = static_cast<u16>(*word | pbd_spectator_pad_word());
			return word;
		}

		// The menu reads the controller every 8 ms while it is open and while its closing press is released, and otherwise only
		// looks for Practice's open request every 50 ms.
		constexpr int settings_open_interval_ms = 8, settings_idle_interval_ms = 50;
		// Longer than the launcher's own 10 s close deadline (it polls for a navigate request every 250 ms): the launcher acts first.
		constexpr u64 settings_leave_grace_ms = 15000;
		bool settled_rows(u64 changed, u64 now)
		{
			return pbd::settings_menu::rows_settled(changed, pbd::settings_menu::composed_ms().load(std::memory_order_relaxed), now);
		}

		// Written whole and renamed into place, so the launcher never reads half a file. The error when it could not be, taken
		// before the temporary file is removed.
		std::optional<fs::error> replace_file(const std::string& path, const std::string& text)
		{
			fs::pending_file file(path);
			if (file.file.write_checked(text.data(), text.size()) == text.size() && file.commit(true, true))
				return std::nullopt;
			return fs::g_tls_error;
		}

		// While the game presents nothing (a paused replay, a held boundary), a flip for the menu alone draws it.
		bool game_presents_nothing(u64 now)
		{
			return now - pbd::settings_menu::composed_ms().load(std::memory_order_relaxed) > 50;
		}
		void draw_change_now()
		{
			if (game_presents_nothing(steady_ms()))
				rsx::set_native_ui_flip();
		}
	} // namespace

	std::unique_ptr<settings_menu> settings_menu::create(gs_frame& frame)
	{
		if (!pbd::settings_menu::available())
			return nullptr;
		return std::make_unique<settings_menu>(frame);
	}

	settings_menu::settings_menu(gs_frame& frame)
		: m_frame(frame)
	{
		// Start with the launcher's choices even when Settings is never opened.
		const auto* json = pbd::configuration::current().find("PBD_GAME_SETTINGS_JSON");
		if (json)
			pbd::try_optional([&]
				{
					m_state.model.current.indicators = pbd::settings_menu::saved_indicators(json);
				});
		pbd::match_indicators::output.clear();
		pbd::match_indicators::output.choose(m_state.model.current.indicators);
		QObject::connect(&m_timer, &QTimer::timeout, &m_frame, [this]()
			{
				tick();
			});
		m_timer.start(settings_idle_interval_ms);
		gui_log.notice("PBD settings: the in-game Settings menu is available (%s); changes go to %s; Return to Launcher and Exit Game: %s",
			std::string(pbd::settings_menu::run_text(pbd::settings_menu::this_run())),
			m_state.changes_file ? env::to_utf8(*m_state.changes_file) : std::string("nowhere (no run folder)"),
			m_state.navigate_file ? env::to_utf8(*m_state.navigate_file) : std::string("not offered (no request file)"));
#ifdef _WIN32
		if (const auto launcher = pbd::settings_menu::launcher_process_id())
			gui_log.notice("PBD settings: while in front, the game window lets the launcher (process %u) take the foreground", *launcher);
		else
			gui_log.notice("PBD settings: no launcher process named (PBD_LAUNCHER_PID); a lobby turn cannot bring the launcher over this window");
#endif
	}

	settings_menu::~settings_menu()
	{
		m_timer.stop();
		if (m_state.started && pbd::watch_view::changed())
			pbd::settings_menu::note_watch_view(m_state.model, pbd::watch_view::name(pbd::watch_view::current()));
		write_changes();
		pbd::settings_menu::showing().store(false, std::memory_order_release);
		pbd::settings_menu::release_pad(0);
		pbd::settings_menu::pointer_captured().store(false, std::memory_order_release);
		pbd::settings_menu::publish({});
	}

	void settings_menu::grant_launcher_foreground()
	{
#ifdef _WIN32
		// Keep the launcher's foreground grant valid after keyboard and mouse input.
		if (const auto launcher = pbd::settings_menu::launcher_process_id();
			launcher && m_frame.isActive() && pbd::settings_menu::this_run() != pbd::settings_menu::run_kind::online_set)
			AllowSetForegroundWindow(*launcher);
#endif
	}

	bool settings_menu::fullscreen() const
	{
		const auto& host = *m_frame.m_game_host;
		return host.configured() ? host.fullscreen() : m_frame.visibility() == QWindow::FullScreen;
	}

	// The pointer shows while the menu is open, also in fullscreen.
	void settings_menu::show_pointer()
	{
		m_frame.m_mousehide_timer.stop();
		m_frame.m_show_mouse.store(true);
		m_frame.setCursor(Qt::ArrowCursor);
	}

	void settings_menu::stop_polling()
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		if (s.menu.open)
		{
			s.menu.hide();
			menu::showing().store(false, std::memory_order_release);
			write_changes();
			publish();
		}
		s.releasing = 0;
		menu::release_pad(0);
	}

	bool settings_menu::suppress_for_broadcast()
	{
		if (!pbd::spectator::broadcast_active(static_cast<u64>(Emu.GetEmulationIdentifier())))
			return false;
		namespace menu = pbd::settings_menu;
		if (m_state.menu.open)
			close();
		stop_polling();
		menu::pointer_captured().store(false, std::memory_order_release);
		// Discard presses made during Broadcast so changing back to Watch cannot reopen a queued menu.
		menu::take_open_request();
		menu::take_top_open_request();
		menu::take_controls_open_request();
		menu::take_leave_request();
		m_timer.setInterval(settings_idle_interval_ms);
		return true;
	}

	void settings_menu::poll_closed(const std::optional<u16>& held)
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		if (const auto leave = menu::take_leave_request())
		{
			choose_leave(static_cast<u32>(*leave));
			return;
		}
		if (menu::take_open_request())
		{
			open(false);
			return;
		}
		if (menu::take_top_open_request())
		{
			open(true);
			return;
		}
		if (const auto device = menu::take_controls_open_request())
		{
			open(false);
			if (!s.menu.open)
				return;
			// Button setup from offline play's player question: the Controls page alone, on the first action of that
			// controller's own layout.
			s.menu.has_top = false;
			s.menu.controls_only = true;
			s.menu.level = menu::page::controls;
			s.menu.controls_focus = 1;
			menu::show_controller(s.model, *device);
			++s.menu.revision;
			publish();
			return;
		}
		// A busy pad lock says nothing about releases. Never add a button to the closing read.
		if (s.releasing && held)
		{
			s.releasing = menu::still_down(*held);
			if (!s.releasing)
				m_timer.setInterval(settings_idle_interval_ms);
		}
	}

	void settings_menu::refresh_inputs()
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		const auto input = pbd::controllers::settings::read();
		const auto input_display = pbd::controllers::read_display();
		if (s.input_display.device != input_display.device || s.input_display.family != input_display.family || s.input_display.keys != input_display.keys)
		{
			s.input_display = input_display;
			++s.menu.revision;
		}
		if (input.available && s.model.controllers != input.devices)
		{
			s.model.controllers = input.devices;
			++s.menu.revision;
		}
		const auto rows = menu::shown_entries(s.model);
		// A recording that ends at its 60-minute limit, or an encoder that stops, changes the recording row while the menu is open.
		const bool clips_changed = m_frame.m_clips && pbd::clips::refresh_row(s.menu, s.model, m_frame.m_clips->available(), m_frame.m_clips->recording());
		if (clips_changed)
			++s.menu.revision;
		// The delay a change is heading to, and whether the set still allows one, follow the game while the menu is open.
		if (menu::set_delay_board(s.model, pbd::set_delay::load(), pbd::set_delay::request_waiting()))
			++s.menu.revision;
		if (clips_changed || rows != menu::shown_entries(s.model))
			s.rows_changed_ms = steady_ms();
	}

	void settings_menu::list_outputs()
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		if (!s.menu.open || s.menu.level != menu::page::settings || s.model.online || s.outputs_listed)
			return;
		s.outputs_listed = true;
		s.model.audio_outputs = pbd::settings_devices::audio_outputs();
		++s.menu.revision;
	}

	// The replay and spectating HUD's view, once the player changed it (pbd_watch_view.h), is saved like any setting. A press
	// with the menu never opened takes the session's values first, as the volume keys do.
	void settings_menu::follow_hud_view()
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		const auto revision = pbd::watch_view::revision();
		if (revision == s.view_revision)
			return;
		s.view_revision = revision;
		if (!pbd::watch_view::changed())
			return;
		if (!s.started)
			take_values();
		if (menu::note_watch_view(s.model, pbd::watch_view::name(pbd::watch_view::current())))
			write_changes();
	}

	// The challenge list and the volume as the launcher set them since the last tick.
	void settings_menu::follow_launcher()
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		if (!s.started)
			return;
		const auto changed = [&]
		{
			++s.menu.revision;
			write_changes();
			publish();
		};
		if (menu::refresh_launcher_strip(s.model))
			changed();
		const auto audio = pbd::player_volume::read();
		if (s.audio_revision == audio.revision)
			return;
		menu::launcher_audio(s.model, audio.volume, audio.muted, audio.revision);
		s.audio_revision = audio.revision;
		changed();
	}

	// True once nothing ended this run after Return to Launcher or Exit Game: the game closes as a click on its close button
	// would.
	bool settings_menu::close_unanswered_leave()
	{
		auto& s = m_state;
		if (!s.menu.leaving || !s.leave_by_ms || s.shutdown_asked || steady_ms() < s.leave_by_ms)
			return false;
		s.shutdown_asked = true;
		gui_log.warning("PBD menu: this run was not ended within %u s of the request; the game closes itself", settings_leave_grace_ms / 1000);
		m_frame.m_game_host->shutdown();
		Emu.GracefulShutdown(true, true);
		m_frame.hide_on_close();
		return true;
	}

	void settings_menu::tick()
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		grant_launcher_foreground();
		write_menu_state();
		if (Emu.IsStopped())
		{
			stop_polling();
			return;
		}
		if (suppress_for_broadcast())
			return;
		// The set of a held game ended under the open menu, which must not wait for the next set.
		if (s.menu.open && !menu::offered())
		{
			close();
			stop_polling();
		}
		follow_hud_view();
		follow_launcher();
		const auto held = pbd_menu_pad_word_try();
		if (!s.menu.open)
		{
			poll_closed(held);
			return;
		}
		if (close_unanswered_leave())
			return;
#ifdef _WIN32
		// Renew the foreground grant through the release of the input that chose Return to Launcher.
		if (const auto launcher = menu::launcher_process_id();
			launcher && s.menu.leaving && s.leave_by_ms && s.menu.chosen() == menu::entry::launcher && m_frame.isActive())
			AllowSetForegroundWindow(*launcher);
#endif
		// The pad lock is busy (the pad thread is waiting on this thread); the next tick reads it.
		if (!held)
			return;
		const u64 now = steady_ms();
		refresh_inputs();
		list_outputs();
		result(menu::poll_rows(s.menu, s.model, *held, now, settled_rows(s.rows_changed_ms, now)), *held);
		list_outputs();
		publish();
		// About 30 times a second.
		if (s.menu.open && game_presents_nothing(now) && now - s.last_flip_ms >= 33)
		{
			s.last_flip_ms = now;
			rsx::set_native_ui_flip();
		}
	}

	void settings_menu::escape()
	{
		if (suppress_for_broadcast())
			return;
		auto& s = m_state;
		// The Esc shortcut does not auto-repeat (shortcut_settings.cpp), so a held Esc acts once. It goes back as Circle does: out
		// of an open list, otherwise out of the menu.
		if (s.menu.open)
			result(s.menu.back(s.model));
		else
			open(true);
		publish();
	}

	// The values in effect now. The first call also keeps them as the session's start, which the changes file is compared
	// with; a later one takes what moved since the menu last closed (Alt+Enter, the volume keys).
	void settings_menu::take_values()
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		auto& m = s.model;
		const auto displays = pbd::settings_devices::game_displays(m_frame.winId());
		menu::values now;
		now.indicators = m.current.indicators;
		const auto audio = pbd::player_volume::read();
		now.volume = std::clamp(audio.volume, 0, 100);
		m.audio_muted = audio.muted;
		m.audio_revision = audio.revision;
		s.audio_revision = audio.revision;
		now.resolution = static_cast<u32>(g_cfg.video.resolution_scale_percent.get());
		now.fullscreen = fullscreen();
		now.vsync = g_cfg.video.vsync.get() != vsync_mode::off;
		now.audio_output = g_cfg.audio.audio_device.to_string();
		now.display = displays.current;
		const auto input = pbd::controllers::settings::read();
		if (input.available)
			now.input = input.current;
		m.controllers = input.devices;
		m.online = menu::this_run() == menu::run_kind::online_set;
		m.practice = menu::this_run() == menu::run_kind::practice;
		m.borderless = g_cfg.video.vk.exclusive_fullscreen_mode.get() == vk_exclusive_fs_mode::disable;
		if (!s.started)
		{
			s.started = true;
			if (const char* json = pbd::configuration::current().find("PBD_GAME_SETTINGS_JSON"))
				now.online_strip = menu::saved_online_strip(json);
			m.start = now;
			m.current = now;
			menu::refresh_launcher_strip(m);
			s.written = menu::changes_json(m);
		}
		else
		{
			// The device and the monitor stay as the player chose them for the next session.
			m.current.volume = now.volume;
			m.current.resolution = now.resolution;
			m.current.fullscreen = now.fullscreen;
			m.current.vsync = now.vsync;
			m.current.input = now.input;
			menu::refresh_launcher_strip(m);
		}
		now.online_strip = m.current.online_strip;
		m.applied = now;
		m.displays = displays.list;
	}

	// The volume keys step the player's volume by 5 within the launcher's range. Like the menu's Volume row they set the
	// player's volume, so a host mute stays on and brings the new level back when it ends, and the change is saved.
	void settings_menu::volume_key(settings_menu* menu, int step)
	{
		if (menu && !menu->m_state.started)
			menu->take_values();
		const int volume = std::clamp(pbd::player_volume::get() + step, 0, 100);
		pbd::player_volume::set(volume);
		if (!pbd::spectator::broadcast_active(static_cast<u64>(Emu.GetEmulationIdentifier())))
			rsx::overlays::queue_message(localized_string(localized_string_id::AUDIO_CHANGED, "%d%%", volume), 3'000'000, {},
				rsx::overlays::message_pin_location::top_left, {}, true, true);
		if (menu)
		{
			menu->m_state.menu.volume_key(menu->m_state.model, volume);
			menu->write_changes();
		}
	}

	void settings_menu::open(bool from_escape)
	{
		if (suppress_for_broadcast())
			return;
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		if (s.menu.open || Emu.IsStopped() || !menu::offered())
			return;
		// Practice's Settings row may have asked for this open moments before Esc did; a request left pending would reopen the
		// menu as soon as it closes.
		menu::take_open_request();
		menu::take_top_open_request();
		auto& m = s.model;
		take_values();
		if (m_frame.m_clips)
			menu::set_clips(m, m_frame.m_clips->available(), m_frame.m_clips->recording());
		// Audio enumeration can stall the window thread. List outputs only when the settings page first needs them.
		s.outputs_listed = false;
		if (m.audio_outputs.empty())
			m.audio_outputs = {{std::string(menu::default_audio_output), std::string(menu::default_audio_label)}};
		// The press that opened the menu (Cross on Practice's row) waits for its release; a busy pad lock counts as held. Esc opens
		// on the top level where the launcher can be asked to end this run; Practice's Settings row opens the settings page.
		// The online top level keeps Controls and the three local indicators available with or without a delay row.
		menu::set_delay_board(m, pbd::set_delay::load(), pbd::set_delay::request_waiting());
		s.menu.show(pbd_menu_pad_word_try().value_or(0xffff), m.online || (from_escape && s.navigate_file.has_value()));
		s.menu.controls_only = false;
		if (s.menu.focus >= menu::settings_rows(m).size())
			s.menu.focus = 0;
		menu::claim().store(true, std::memory_order_release);
		menu::showing().store(true, std::memory_order_release);
		// Over Practice's fight, Practice pauses as START does and opens its menu under this one. A Return to Game left from an
		// earlier open must not resume this pause.
		menu::take_practice_resume();
		if (from_escape && pbd::practice::requested())
			menu::request_practice_pause();
		s.releasing = 0;
		m_timer.setInterval(settings_open_interval_ms);
		show_pointer();
		publish();
		draw_change_now();
		gui_log.notice("PBD settings: opened (%s)", from_escape ? "Esc" : "Practice menu");
	}

	// Return to Launcher or Exit Game from the replay's Options menu (pbd::settings_menu::request_leave): this menu opens on its
	// top level with that row chosen, so the player sees the same leaving line and the launcher gets the same request.
	void settings_menu::choose_leave(u32 row)
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		if (!s.navigate_file || row >= menu::entry_count)
			return;
		open(true);
		if (!s.menu.open || !s.menu.has_top)
			return;
		s.menu.top_focus = row;
		result(s.menu.pick(static_cast<menu::entry>(row)));
		publish();
	}

	void settings_menu::result(pbd::settings_menu::effect effect, std::optional<u16> held)
	{
		auto& s = m_state;
		switch (effect)
		{
		case pbd::settings_menu::effect::controls:
			if (pbd::settings_menu::submit_controls(s.model))
				write_changes();
			else
			{
				s.menu.notice = "That controller is unavailable. Choose a connected controller.";
				++s.menu.revision;
			}
			break;
		case pbd::settings_menu::effect::indicators:
			s.model.applied.indicators = s.model.current.indicators;
			pbd::match_indicators::output.choose(s.model.current.indicators);
			write_changes();
			break;
		case pbd::settings_menu::effect::strip:
			write_changes();
			break;
		case pbd::settings_menu::effect::volume:
			pbd::player_volume::set(s.model.current.volume);
			s.model.applied.volume = s.model.current.volume;
			write_changes();
			break;
		case pbd::settings_menu::effect::apply:
			// Back from the settings page to the top level: the video rows apply as they would on a close.
			apply_video();
			write_changes();
			break;
		case pbd::settings_menu::effect::close:
			close(held);
			break;
		case pbd::settings_menu::effect::navigate:
			navigate();
			break;
		case pbd::settings_menu::effect::delay:
			pbd::set_delay::request(s.model.delay.value);
			break;
		case pbd::settings_menu::effect::record:
			// The menu closes first, so a new recording starts on the game rather than on the menu.
			close(held);
			if (m_frame.m_clips)
				m_frame.m_clips->set_recording(!m_state.model.recording);
			break;
		case pbd::settings_menu::effect::none:
			break;
		}
	}

	void settings_menu::apply_video()
	{
		auto& m = m_state.model;
		// The video rows together, once: the render scale applies at the next flip (render targets are rescaled), VSync and the
		// window mode each rebuild the swapchain.
		if (m.current.resolution != m.applied.resolution)
		{
			g_cfg.video.resolution_scale_percent.set(m.current.resolution);
			gui_log.notice("PBD settings: render scale %u percent", m.current.resolution);
		}
		if (m.current.vsync != m.applied.vsync)
		{
			g_cfg.video.vsync.set(m.current.vsync ? vsync_mode::full : vsync_mode::off);
			gui_log.notice("PBD settings: VSync %s", m.current.vsync ? "on" : "off");
		}
		if (pbd::settings_menu::toggle_window_on_close(m, fullscreen()))
		{
			m_frame.toggle_fullscreen();
			gui_log.notice("PBD settings: %s", m.current.fullscreen ? "fullscreen" : "windowed");
		}
		m.applied.resolution = m.current.resolution;
		m.applied.vsync = m.current.vsync;
		m.applied.fullscreen = m.current.fullscreen;
	}

	void settings_menu::close(std::optional<u16> held)
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		// Pad closes use the exact read that triggered the action. Esc and pointer closes take a fresh reading.
		if (!held)
			held = pbd_menu_pad_word_try();
		s.releasing = held.value_or(s.menu.previous);
		if (s.menu.open)
			s.menu.hide();
		apply_video();
		// Closing a menu that Esc opened on its top level returns to the game: Practice's pause menu under it resumes the fight.
		if (s.menu.has_top && pbd::practice::requested())
			menu::request_practice_resume();
		menu::showing().store(false, std::memory_order_release);
		menu::release_pad(s.releasing);
		if (!s.releasing)
			m_timer.setInterval(settings_idle_interval_ms);
		write_changes();
		publish();
		m_frame.handle_cursor(m_frame.visibility(), false, false, true);
		draw_change_now();
		gui_log.notice("PBD settings: closed");
	}

	void settings_menu::navigate()
	{
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		const auto chosen = s.menu.chosen();
		const std::string target(menu::entry_targets[static_cast<u32>(chosen)]);
		const std::string text = menu::navigate_json(chosen);
		// The player's settings changes first: the launcher saves them when this run ends.
		write_changes();
		if (!s.navigate_file || text.empty())
		{
			s.menu.cancel_leave("The launcher can't be asked from here.");
			publish();
			return;
		}
		// Written whole and renamed into place, so the launcher never reads half a request.
		const std::string path = env::to_utf8(*s.navigate_file);
		fs::pending_file file(path);
		const bool written = file.file.write_checked(text.data(), text.size()) == text.size();
#ifdef _WIN32
		// Grant the launcher foreground access before publishing its request; it may react immediately.
		if (const auto launcher = menu::launcher_process_id(); launcher && written && chosen == menu::entry::launcher)
			AllowSetForegroundWindow(*launcher);
#endif
		if (!written || !file.commit(true, true))
		{
			gui_log.error("PBD menu: the request for %s could not be written to %s (%s)", target, path, fs::g_tls_error);
			s.menu.cancel_leave("The launcher could not be asked. Try again, or close the game.");
			publish();
			return;
		}
		// The menu stays up saying so and holds the controller until the launcher ends this run.
		s.leave_by_ms = steady_ms() + settings_leave_grace_ms;
		publish();
		gui_log.notice("PBD menu: %s chosen; the launcher was asked to end this %s (%s)", target, std::string(menu::run_text(menu::this_run())), path);
	}

	void settings_menu::publish()
	{
		write_menu_state();
		auto& s = m_state;
		if (s.published == s.menu.revision)
			return;
		s.published = s.menu.revision;
		pbd::settings_menu::publish(pbd::settings_menu::make_view(s.model, s.menu, pbd::settings_menu::this_run()));
	}

	// This run's launcher reads the latest state every quarter second. Keep it apart from the settings patch so an Esc
	// or Alt-Tab transition cannot replay an older settings edit. No writes while the state stays the same.
	void settings_menu::write_menu_state()
	{
		auto& s = m_state;
		if (!s.changes_file || pbd::settings_menu::this_run() != pbd::settings_menu::run_kind::practice)
			return;
		bool front = m_frame.isActive();
#ifdef _WIN32
		const auto root = GetAncestor(reinterpret_cast<HWND>(m_frame.winId()), GA_ROOT);
		front = root && root == GetForegroundWindow();
#endif
		const auto text = pbd::settings_menu::menu_state_json(s.menu.open, front);
		if (text == s.menu_state_written)
			return;
		const std::string path = env::to_utf8(*s.changes_file) + ".menu-state";
		if (const auto error = replace_file(path, text))
		{
			// Tried again on the next tick.
			if (!std::exchange(s.menu_state_failed, true))
				gui_log.error("PBD settings: the menu's state could not be written to %s (%s)", path, *error);
			return;
		}
		s.menu_state_written = text;
	}

	void settings_menu::write_changes()
	{
		auto& s = m_state;
		if (!s.started || !s.changes_file)
			return;
		const std::string text = pbd::settings_menu::changes_json(s.model);
		if (text == s.written)
			return;
		const std::string path = env::to_utf8(*s.changes_file);
		if (const auto error = replace_file(path, text))
		{
			gui_log.error("PBD settings: the changes could not be written to %s (%s)", path, *error);
			return;
		}
		s.written = text;
		pbd::settings_menu::note_changes_sent(s.model);
		gui_log.notice("PBD settings: changes written: %s", text);
	}

	std::optional<std::pair<float, float>> settings_menu::canvas_point(const QPointF& position)
	{
		const auto game = hooks::area(m_frame);
		const auto& viewport = game.viewport;
		// The menu is drawn in physical pixels over the game's picture.
		const auto [px, py] = hooks::pixels(m_frame, game, position);
		const auto at = pbd::overlay_canvas::under_pointer(pbd::display_shape::requested(),
			{static_cast<float>(viewport.x1), static_cast<float>(viewport.y1), static_cast<float>(viewport.width()), static_cast<float>(viewport.height())},
			px, py);
		if (!at)
			return std::nullopt;
		return std::pair{at->x, at->y};
	}

	// The pointer moved over the open menu, or a button went down on it.
	void settings_menu::point_in_menu(QEvent* ev)
	{
		auto& s = m_state;
		const auto type = ev->type();
		if (type == QEvent::MouseButtonRelease || type == QEvent::MouseButtonDblClick)
			return;
		const auto* mouse = type == QEvent::Enter ? nullptr : static_cast<QMouseEvent*>(ev);
		if (hooks::clicks(*ev, Qt::RightButton))
		{
			// As Circle does.
			result(s.menu.back(s.model));
			return;
		}
		if (const auto point = canvas_point(mouse ? mouse->position() : static_cast<QEnterEvent*>(ev)->position()))
		{
			// A click aimed at a row that has just moved or changed would press what took its place, which may leave the game.
			if (settled_rows(s.rows_changed_ms, steady_ms()))
				result(s.menu.pointer(s.model, point->first, point->second, hooks::clicks(*ev, Qt::LeftButton)));
		}
	}

	bool settings_menu::pointer_event(QEvent* ev)
	{
		if (suppress_for_broadcast())
			return false;
		namespace menu = pbd::settings_menu;
		auto& s = m_state;
		const auto type = ev->type();
		if (type == QEvent::FocusOut)
		{
			menu::pointer_captured().store(false, std::memory_order_release);
			return false;
		}
		if (Emu.IsStopped() || !menu::pointer_owned())
			return false;
		const bool press = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick;
		if (type == QEvent::Enter || type == QEvent::MouseMove || press || type == QEvent::MouseButtonRelease)
		{
			show_pointer();
			if (press)
				menu::pointer_captured().store(true, std::memory_order_release);
			if (s.menu.open)
			{
				point_in_menu(ev);
				publish();
			}
			// A press made in the menu owns its release: neither the game nor a Practice menu under it sees the button go up.
			if (type == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(ev)->buttons() == Qt::NoButton)
			{
				menu::pointer_captured().store(false, std::memory_order_release);
				pbd::practice::mouse::captured_buttons().store(false, std::memory_order_release);
			}
			return true;
		}
		if (type == QEvent::Wheel)
		{
			if (s.menu.open)
			{
				const auto delta = static_cast<QWheelEvent*>(ev)->angleDelta().y();
				if (delta && settled_rows(s.rows_changed_ms, steady_ms()))
					result(s.menu.wheel(s.model, delta > 0));
				publish();
			}
			return true;
		}
		return type == QEvent::Leave;
	}
} // namespace pbd::game_window
