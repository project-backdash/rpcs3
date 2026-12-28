#include "rpcs3qt/pbd_game_host.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "pbd_game_host_keys.h"
#include "pbd_window_host.h"

#include <QEvent>

#include <memory>
#include <stdexcept>

namespace pbd::game_host
{
#if !defined(_WIN32) && !defined(__linux__)
	std::unique_ptr<window_host> make_window_host(QWindow&)
	{
		if (const auto requested = pbd::configuration::current().read_utf8("PBD_GAME_HOST"); requested && !requested->empty())
			throw std::runtime_error("game_host_not_available");
		return std::make_unique<window_host>();
	}
#endif

	window::window(QWindow& game) : m_host(make_window_host(game))
	{
		if (!configured())
			pbd::output_gain::output().visible(pbd::output_gain::initially_visible(nullptr, pbd::session_mode::quiet_window_text()));
	}
	window::~window()
	{
		shutdown();
	}
	bool window::managed() const
	{
		return m_host->managed();
	}
	bool window::configured() const
	{
		return m_host->configured();
	}
	bool window::attached() const
	{
		return configured() && native_handle();
	}
	bool window::focused() const
	{
		return m_host->focused();
	}
	std::uintptr_t window::native_handle() const
	{
		return m_host->native_handle();
	}
	int window::width_px() const
	{
		return m_host->width_px();
	}
	int window::height_px() const
	{
		return m_host->height_px();
	}
	display_rate::sample window::refresh_rate() const
	{
		return m_host->refresh_rate();
	}
	bool window::visible() const
	{
		return m_host->visible();
	}
	bool window::fullscreen() const
	{
		return m_host->fullscreen();
	}
	void window::show_loading()
	{
		m_host->show_loading();
	}
	void window::toggle_fullscreen()
	{
		m_host->toggle_fullscreen();
	}
	void window::first_frame()
	{
		m_host->first_frame();
	}
	void window::shutdown()
	{
		m_host->shutdown();
	}
	bool window::event(QEvent* event)
	{
		if (m_host->event(event))
			return true;
		return configured() && fullscreen_event(event, [this]
								   {
									   toggle_fullscreen();
								   });
	}
} // namespace pbd::game_host
