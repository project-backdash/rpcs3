#pragma once

#include "shortcut_settings.h"
#include "util/types.hpp"
#include "Utilities/geometry.h"

#include <QtCore/qnamespace.h>

#include <utility>

class gs_frame;
class QEvent;
class QMouseEvent;
class QShowEvent;
class QKeySequence;
class QPointF;

namespace pbd::game_window
{
	// The game window's PBD entry points that reach its private state (gs_frame names this struct a friend).
	struct hooks
	{
		// The launcher-hosted window, the in-game menus and the replay and Practice pointers see each event first. True
		// when one of them took it.
		static bool event(gs_frame& frame, QEvent* ev);
		static void create_controls(gs_frame& frame);
		static bool show_event(gs_frame& frame, QShowEvent* event);
		static bool shortcut(gs_frame& frame, gui::shortcuts::shortcut key, const QKeySequence& sequence);
		static bool show(gs_frame& frame);
		static void before_flip(gs_frame& frame, bool skip_frame);
		static void first_frame();
		static void window_closed();
		static void shutdown(gs_frame& frame);

		// The game's area of the window in physical pixels: the client size, and the picture inside it,
		// which is 4:3 for a 4:3 player.
		struct game_area
		{
			size2u dimensions;
			areau viewport;
		};
		static game_area area(gs_frame& frame);
		// A Qt position, in device-independent pixels, as physical pixels of the window.
		static std::pair<float, float> pixels(gs_frame& frame, const game_area& area, const QPointF& position);
		// Whether `ev` clicks `button`. QWindow sends the second press of a double click before its double-click notice, so only
		// a press clicks: two fast clicks change a setting twice, not three times.
		static bool clicks(const QEvent& ev, Qt::MouseButton button);

	private:
		static bool hosted_event(gs_frame& frame, QEvent* ev);
		static bool menu_pointer(gs_frame& frame, QEvent* ev);
		static bool replay_pointer(gs_frame& frame, QEvent* ev);
		static bool spectator_pointer(gs_frame& frame, QEvent* ev);
		static bool practice_pointer(gs_frame& frame, QEvent* ev);
		static void practice_mouse(gs_frame& frame, const QMouseEvent& mouse);
		static void practice_point(gs_frame& frame, const QPointF& position, bool choose);
		static void show_arrow(gs_frame& frame);
	};
} // namespace pbd::game_window
