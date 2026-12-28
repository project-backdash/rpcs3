#pragma once

#include "Emu/PBD/core/display/pbd_display_rate.h"

#include <cstdint>
#include <memory>

class QEvent;
class QWindow;

namespace pbd::game_host
{
	// Where the game is shown and who controls it: what pbd::game_host::window asks of each platform. As it stands here it
	// is a window of the game's own that no launcher controls.
	class window_host
	{
	public:
		virtual ~window_host() = default;
		// A launcher started this game and sends it commands.
		virtual bool managed() const
		{
			return false;
		}
		// That launcher also decides when the game is shown; a managed game that is not configured keeps its own window.
		virtual bool configured() const
		{
			return false;
		}
		virtual bool focused() const
		{
			return false;
		}
		virtual bool fullscreen() const
		{
			return false;
		}
		virtual bool visible() const
		{
			return false;
		}
		// The window the game is drawn in, or 0 while there is none.
		virtual std::uintptr_t native_handle() const
		{
			return 0;
		}
		virtual int width_px() const
		{
			return 0;
		}
		virtual int height_px() const
		{
			return 0;
		}
		virtual display_rate::sample refresh_rate() const
		{
			return {};
		}
		virtual void show_loading() {}
		virtual void first_frame() {}
		virtual void toggle_fullscreen() {}
		// True when the event was the host's own and goes no further.
		virtual bool event(QEvent*)
		{
			return false;
		}
		virtual void shutdown() {}
	};

	// This platform's host for `game`, from the launcher's contract. Throws when the launcher asked for one that cannot be made.
	std::unique_ptr<window_host> make_window_host(QWindow& game);
} // namespace pbd::game_host
