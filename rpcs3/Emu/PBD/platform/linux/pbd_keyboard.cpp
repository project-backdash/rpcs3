#include "Emu/PBD/platform/linux/pbd_keyboard.h"

#include <QGuiApplication>
#include <QKeyEvent>

namespace pbd::linux_keyboard
{
	void observe(QEvent* event)
	{
		std::lock_guard lock(mutex);
		if (event->type() == QEvent::FocusOut || event->type() == QEvent::WindowDeactivate)
		{
			held.clear();
			pressed_at.clear();
			return;
		}
		if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease)
			return;
		const auto& key = *static_cast<QKeyEvent*>(event);
		if (key.isAutoRepeat())
			return;
		const auto scan = static_cast<int>(position(key.nativeScanCode(), QGuiApplication::platformName()));
		int value = key.key() | (key.modifiers().testFlag(Qt::KeypadModifier) ? keypad : 0);
		if (key.key() == Qt::Key_Shift || key.key() == Qt::Key_Control || key.key() == Qt::Key_Alt ||
			key.key() == Qt::Key_AltGr)
		{
			if (scan == 42 || scan == 54 || scan == 29 || scan == 97 || scan == 56 || scan == 100)
				value = side | scan;
		}
		// Without a scan code the symbol itself identifies a key. Keep it separate from physical positions.
		const int position_id = scan > 0 ? scan : -value;
		if (event->type() == QEvent::KeyPress)
		{
			if (!pressed_at.emplace(position_id, value).second)
				return;
			held.insert(value);
			if (scan > 0 && scan < 128)
				held.insert(physical | scan);
		}
		else if (const auto down = pressed_at.find(position_id); down != pressed_at.end())
		{
			if (const auto symbol = held.find(down->second); symbol != held.end())
				held.erase(symbol);
			pressed_at.erase(down);
			if (scan > 0 && scan < 128)
				held.erase(physical | scan);
		}
	}
} // namespace pbd::linux_keyboard
