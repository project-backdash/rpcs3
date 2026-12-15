#include "pbd_test.h"
#ifdef __linux__
#include "Emu/PBD/platform/linux/pbd_keyboard.h"
#include "Emu/PBD/platform/qt/pbd_game_host_keys.h"

PBD_TEST(PbdLinuxKeyboard, FullscreenOverridesTheWindowRecordingShortcut)
{
	using pbd::test::check;
	int toggles = 0;
	auto toggle = [&] { ++toggles; };
	QKeyEvent shortcut(QEvent::ShortcutOverride, Qt::Key_F11, Qt::NoModifier);
	shortcut.ignore();
	check(pbd::game_host::fullscreen_event(&shortcut, toggle));
	check(shortcut.isAccepted() && toggles == 0);
	QKeyEvent down(QEvent::KeyPress, Qt::Key_F11, Qt::NoModifier);
	check(pbd::game_host::fullscreen_event(&down, toggle));
	check(toggles == 1);
	QKeyEvent repeat(QEvent::KeyPress, Qt::Key_F11, Qt::NoModifier, {}, true);
	check(pbd::game_host::fullscreen_event(&repeat, toggle));
	QKeyEvent up(QEvent::KeyRelease, Qt::Key_F11, Qt::NoModifier);
	check(pbd::game_host::fullscreen_event(&up, toggle));
	check(toggles == 1);
	for (const auto modifiers : {Qt::ShiftModifier, Qt::ControlModifier, Qt::AltModifier})
	{
		QKeyEvent modified(QEvent::ShortcutOverride, Qt::Key_F11, modifiers);
		check(!pbd::game_host::fullscreen_event(&modified, toggle));
	}
	QKeyEvent other(QEvent::ShortcutOverride, Qt::Key_F10, Qt::NoModifier);
	check(!pbd::game_host::fullscreen_event(&other, toggle));
}

PBD_TEST(PbdLinuxKeyboard, FocusLossAndReleaseClearHeldInput)
{
	using pbd::test::check;
	QKeyEvent down(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier);
	pbd::linux_keyboard::observe(&down);
	check(pbd::linux_keyboard::pressed("A"));
	QKeyEvent up(QEvent::KeyRelease, Qt::Key_A, Qt::NoModifier);
	pbd::linux_keyboard::observe(&up);
	check(!pbd::linux_keyboard::pressed("A"));
	pbd::linux_keyboard::observe(&down);
	QEvent lost(QEvent::FocusOut);
	pbd::linux_keyboard::observe(&lost);
	check(!pbd::linux_keyboard::pressed("A"));
}

PBD_TEST(PbdLinuxKeyboard, PositionBindingsKeepTheScanAcrossAChangedSymbol)
{
	using pbd::test::check;
	check(pbd::linux_keyboard::position(11, u"xcb") == 3);
	check(pbd::linux_keyboard::position(11, u"wayland") == 3);
	check(pbd::linux_keyboard::position(11, u"wayland-egl") == 3);
	check(pbd::linux_keyboard::position(0, u"wayland") == 0);
	const auto platform = QGuiApplication::platformName();
	const auto scan = platform == QStringLiteral("xcb") || platform.startsWith(QStringLiteral("wayland")) ? 11u : 3u;
	QKeyEvent down(QEvent::KeyPress, 0xc9, Qt::NoModifier, scan, 0, 0);
	pbd::linux_keyboard::observe(&down);
	check(pbd::linux_keyboard::pressed("Scan:3:e9"));
	check(pbd::linux_keyboard::pressed("Scan:3:32"));
	check(pbd::linux_keyboard::pressed("É"));
	check(!pbd::linux_keyboard::pressed("Scan:4:e8"));
	QKeyEvent up(QEvent::KeyRelease, Qt::Key_2, Qt::NoModifier, scan, 0, 0);
	pbd::linux_keyboard::observe(&up);
	check(!pbd::linux_keyboard::pressed("Scan:3:e9"));
	QEvent lost(QEvent::FocusOut);
	pbd::linux_keyboard::observe(&lost);
}
#endif
