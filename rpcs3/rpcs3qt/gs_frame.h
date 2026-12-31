// Modified by Project Backdash, 2026-12-10 to 2026-12-27.
#pragma once

#include "shortcut_handler.h"
#include "progress_indicator.h"
#include "util/types.hpp"
#include "util/atomic.hpp"
#include "util/media_utils.h"
#include "Emu/RSX/GSFrameBase.h"

#include <QWindow>
#include <QPaintEvent>
#include <QTimer>

#include <memory>
#include <vector>

class gui_settings;
enum class video_renderer;
namespace pbd::game_host
{
	class window;
}
namespace pbd::clips
{
	class controller;
}
namespace pbd::game_window
{
	class settings_menu;
	struct hooks;
} // namespace pbd::game_window

class gs_frame : public QWindow, public GSFrameBase
{
	Q_OBJECT

	// PBD: the in-game Settings menu and the PBD pointer routing drive this window (pbd_game_window*.h).
	friend class pbd::game_window::settings_menu;
	friend struct pbd::game_window::hooks;

private:
	// taskbar progress
	std::unique_ptr<progress_indicator> m_progress_indicator;

	shortcut_handler* m_shortcut_handler = nullptr;

	QRect m_initial_geometry;

	std::shared_ptr<gui_settings> m_gui_settings;
	QTimer m_mousehide_timer;

	u64 m_frames = 0;
	std::string m_window_title;
	Visibility m_last_visibility = Visibility::Windowed;
	Visibility m_visibility = Visibility::Windowed;
	atomic_t<bool> m_is_closing = false;
	atomic_t<bool> m_show_mouse = true;
	bool m_disable_mouse = false;
	bool m_disable_kb_hotkeys = false;
	bool m_mouse_hide_and_lock = false;
	bool m_show_mouse_in_fullscreen = false;
	bool m_lock_mouse_in_fullscreen = true;
	bool m_hide_mouse_after_idletime = false;
	u32 m_hide_mouse_idletime = 2000; // ms
	bool m_flip_showed_frame = false;
	bool m_start_games_fullscreen = false;
	bool m_ignore_stop_events = false;
	std::unique_ptr<pbd::game_host::window> m_game_host;

	std::shared_ptr<utils::video_encoder> m_video_encoder{};
	std::unique_ptr<pbd::clips::controller> m_clips;
	// The in-game Settings menu in Practice, replays and spectating; null elsewhere.
	std::unique_ptr<pbd::game_window::settings_menu> m_settings;

public:
	explicit gs_frame(QScreen* screen, const QRect& geometry, const QIcon& appIcon, std::shared_ptr<gui_settings> gui_settings, bool force_fullscreen);
	~gs_frame();

	video_renderer renderer() const override { return m_renderer; };
	bool hosted_by_launcher() const;

	void ignore_stop_events() { m_ignore_stop_events = true; }

	draw_context_t make_context() override;
	void set_current(draw_context_t context) override;
	void delete_context(draw_context_t context) override;
	void toggle_fullscreen() override;

	void update_shortcuts();

	// taskbar progress
	void progress_reset(bool reset_limit = false);
	void progress_set_value(int value);
	void progress_increment(int delta);
	void progress_set_limit(int limit);

	/*
		Returns true if the mouse is locked inside the game window.
		Also conveniently updates the cursor visibility, because using it from a mouse handler indicates mouse emulation.
	*/
	bool get_mouse_lock_state();

	bool can_consume_frame() const override;
	bool asynchronous_capture() const override;
	void present_frame_timed(std::vector<u8>&& data, u32 pitch, u32 width, u32 height, bool bgra, u64 time_us) const override;
	void present_frame(std::vector<u8>&& data, u32 pitch, u32 width, u32 height, bool is_bgra) const override;
	void take_screenshot(std::vector<u8>&& data, u32 sshot_width, u32 sshot_height, bool is_bgra) override;

	void update_title(double fps = 0.0) override;

protected:
	video_renderer m_renderer;
	Visibility m_startup_visibility = Visibility::Hidden;

	void paintEvent(QPaintEvent* event) override;
	void showEvent(QShowEvent* event) override;

	void close() override;
	void reset() override;

	bool shown() override;
	void hide() override;
	void show() override;
	void mouseDoubleClickEvent(QMouseEvent* ev) override;

	display_handle_t handle() const override;
#ifdef HAVE_X11
	unsigned long x11_window_id() const override { return static_cast<unsigned long>(winId()); }
#endif

	void flip(draw_context_t context, bool skip_frame = false) override;
	int client_width() override;
	int client_height() override;
	pbd::display_rate::sample client_display_rate() override;
	bool has_alpha() override;

	bool event(QEvent* ev) override;
	bool nativeEvent(const QByteArray& event_type, void* message, qintptr* result) override;

private:
	void load_gui_settings();
	void hide_on_close();
	void toggle_recording();
	void toggle_mouselock();
	void update_cursor();
	void handle_cursor(Visibility visibility, bool visibility_changed, bool active_changed, bool start_idle_timer);

private Q_SLOTS:
	void mouse_hide_timeout();
	void handle_shortcut(gui::shortcuts::shortcut shortcut_key, const QKeySequence& key_sequence);
};
