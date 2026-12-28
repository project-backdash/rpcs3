#pragma once

#include "Emu/PBD/core/display/pbd_game_host_policy.h"
#include <QKeyEvent>

namespace pbd::game_host
{
	template <typename Toggle>
	bool fullscreen_event(QEvent* event, Toggle&& toggle)
	{
		if (event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease)
			return false;
		const auto key = static_cast<QKeyEvent*>(event);
		if (!fullscreen_key(key->key() == Qt::Key_F11, key->modifiers() != Qt::NoModifier))
			return false;
		// Claim the key before Qt's window-scoped recording shortcut can consume its press.
		if (event->type() == QEvent::KeyPress && !key->isAutoRepeat())
			toggle();
		event->accept();
		return true;
	}
} // namespace pbd::game_host
