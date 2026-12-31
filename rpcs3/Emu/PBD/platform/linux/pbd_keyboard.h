#pragma once

#include "Emu/PBD/core/input/pbd_physical_key.h"

#include <QEvent>
#include <QString>
#include <QStringView>
#include <map>
#include <mutex>
#include <set>
#include <string_view>

namespace pbd::linux_keyboard
{
	inline std::mutex mutex;
	inline std::multiset<int> held;
	// The key each place on the keyboard gave when it went down. Its release names another one when the modifier that chose
	// the character is let go first (AltGr+8 is "[" on a German keyboard).
	inline std::map<int, int> pressed_at;
	// Marks in a held key's number, above every Qt::Key: a key by its place on the keyboard, a keypad key, a left or right modifier.
	inline constexpr int physical = 0x10000000, keypad = 0x20000000, side = 0x40000000;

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
			{"Num+Enter", keypad | Qt::Key_Enter}, {"Num++", keypad | Qt::Key_Plus}, {"Num+-", keypad | Qt::Key_Minus},
			{"Num+*", keypad | Qt::Key_Asterisk}, {"Num+/", keypad | Qt::Key_Slash}};
		if (const auto found = names.find(name); found != names.end())
			return found->second;
		if (name.size() == 5 && name.starts_with("Num+") && name.back() >= '0' && name.back() <= '9')
			return keypad | static_cast<int>(name.back());
		const auto text = QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())).toUpper();
		return text.size() == 1 ? text.front().unicode() : 0;
	}

	inline bool pressed(int key)
	{
		std::lock_guard lock(mutex);
		return key && held.contains(key);
	}
	inline bool pressed(std::string_view name)
	{
		return pressed(code(name));
	}

	// Qt owns foreground keyboard events on both X11 and Wayland. Losing activation clears every held key.
	void observe(QEvent* event);
} // namespace pbd::linux_keyboard
