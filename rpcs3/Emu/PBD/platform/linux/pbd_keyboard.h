#pragma once

#include "Emu/PBD/core/input/pbd_physical_key.h"

#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QString>
#include <QStringView>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::linux_keyboard
{
	inline std::mutex mutex;
	inline std::set<int> held;
	inline constexpr int physical = pbd::supported_game::data_block.begin, keypad = 0x20000000, side = 0x40000000;

	// Qt's XCB and Wayland events carry XKB keycodes, eight above the Linux key number.
	inline unsigned position(unsigned scan, QStringView platform)
	{
		const unsigned offset = platform == u"xcb" || platform.startsWith(u"wayland") ? 8 : 0;
		return scan > offset ? scan - offset : 0;
	}

	inline int code(std::string_view name)
	{
		if (const unsigned scan = pbd::physical_key::scan(name))
			return physical | static_cast<int>(scan);
		static const std::map<std::string_view, int> names{
			{"Up", Qt::Key_Up}, {"Down", Qt::Key_Down}, {"Left", Qt::Key_Left}, {"Right", Qt::Key_Right},
			{"Return", Qt::Key_Return}, {"Space", Qt::Key_Space}, {"Backspace", Qt::Key_Backspace}, {"Tab", Qt::Key_Tab},
			{"Ins", Qt::Key_Insert}, {"Del", Qt::Key_Delete}, {"Home", Qt::Key_Home}, {"End", Qt::Key_End},
			{"PgUp", Qt::Key_PageUp}, {"PgDown", Qt::Key_PageDown}, {"Shift Left", side | 42}, {"Shift Right", side | 54},
			{"Ctrl Left", side | 29}, {"Ctrl Right", side | 97}, {"Alt Left", side | 56}, {"Alt Right", side | 100},
			{"Num++", keypad | Qt::Key_Plus}, {"Num+-", keypad | Qt::Key_Minus},
			{"Num+*", keypad | Qt::Key_Asterisk}, {"Num+/", keypad | Qt::Key_Slash}};
		if (const auto found = names.find(name); found != names.end())
			return found->second;
		if (name.size() == 5 && name.starts_with("Num+") && name.back() >= '0' && name.back() <= '9')
			return keypad | static_cast<int>(name.back());
		const auto text = QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())).toUpper();
		return text.size() == 1 ? text.front().unicode() : 0;
	}

	inline bool pressed(std::string_view name)
	{
		const int key = code(name);
		std::lock_guard lock(mutex);
		return key && held.contains(key);
	}

	// Qt owns foreground keyboard events on both X11 and Wayland. Losing activation clears every held key.
	inline void observe(QEvent* event)
	{
		std::lock_guard lock(mutex);
		if (event->type() == QEvent::FocusOut || event->type() == QEvent::WindowDeactivate)
		{
			held.clear();
			return;
		}
		if (event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease)
			return;
		const auto& key = *static_cast<QKeyEvent*>(event);
		if (key.isAutoRepeat())
			return;
		const auto scan = static_cast<int>(position(key.nativeScanCode(), QGuiApplication::platformName()));
		int value = key.key() | (key.modifiers().testFlag(Qt::KeypadModifier) ? keypad : 0);
		if (key.key() == Qt::Key_Shift || key.key() == Qt::Key_Control || key.key() == Qt::Key_Alt)
		{
			if (scan == 42 || scan == 54 || scan == 29 || scan == 97 || scan == 56 || scan == 100)
				value = side | scan;
		}
		if (event->type() == QEvent::KeyPress)
		{
			held.insert(value);
			if (scan > 0 && scan < 128)
				held.insert(physical | scan);
		}
		else
		{
			held.erase(value);
			if (scan > 0 && scan < 128)
				held.erase(physical | scan);
		}
	}
} // namespace pbd::linux_keyboard
