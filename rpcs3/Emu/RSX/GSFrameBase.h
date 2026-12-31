// Modified by Project Backdash, 2026-12-10 to 2026-12-27.
#pragma once

#include "util/types.hpp"
#include <vector>

#include "display.h"
#include "Emu/PBD/core/display/pbd_display_rate.h"
#include "Emu/system_config_types.h"

class GSFrameBase
{
public:
	GSFrameBase() = default;
	GSFrameBase(const GSFrameBase&) = delete;
	virtual ~GSFrameBase() = default;

	virtual void close() = 0;
	virtual void reset() = 0;

	// The renderer the window was created for. Windows are set up for a specific backend (e.g. OpenGL window management is handled by Qt).
	virtual video_renderer renderer() const = 0;

	virtual bool shown() = 0;
	virtual void hide() = 0;
	virtual void show() = 0;
	virtual void toggle_fullscreen() = 0;

	virtual void delete_context(draw_context_t ctx) = 0;
	virtual draw_context_t make_context() = 0;
	virtual void set_current(draw_context_t ctx) = 0;
	virtual void flip(draw_context_t ctx, bool skip_frame = false) = 0;
	virtual int client_width() = 0;
	virtual int client_height() = 0;
	virtual pbd::display_rate::sample client_display_rate() = 0;
	virtual bool has_alpha() = 0;

	virtual display_handle_t handle() const = 0;
#ifdef HAVE_X11
	virtual unsigned long x11_window_id() const = 0;
#endif

	virtual bool can_consume_frame() const = 0;
	virtual bool asynchronous_capture() const { return false; }
	virtual void present_frame_timed(std::vector<u8>&& data, u32 pitch, u32 width, u32 height, bool bgra, u64) const
	{
		present_frame(std::move(data), pitch, width, height, bgra);
	}
	virtual void present_frame(std::vector<u8>&& data, u32 pitch, u32 width, u32 height, bool is_bgra) const = 0;
	virtual void take_screenshot(std::vector<u8>&& sshot_data, u32 sshot_width, u32 sshot_height, bool is_bgra) = 0;

	virtual void update_title(double fps = 0.0) = 0;
};
