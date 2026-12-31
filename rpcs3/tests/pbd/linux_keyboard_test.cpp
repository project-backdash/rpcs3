#include "pbd_test.h"
#ifdef __linux__
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/platform/linux/pbd_keyboard.h"
#include "Emu/PBD/platform/qt/pbd_game_host_keys.h"

PBD_TEST(PbdLinuxKeyboard, KeypadEnterHasItsOwnBinding)
{
	using namespace pbd::linux_keyboard;
	pbd::test::check(code("Num+Enter") == (keypad | Qt::Key_Enter));
	pbd::test::check(code("Return") == Qt::Key_Return);
}

PBD_TEST(PbdLinuxKeyboard, FullscreenOverridesTheWindowRecordingShortcut)
{
	using pbd::test::check;
	int toggles = 0;
	auto toggle = [&]
	{
		++toggles;
	};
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

PBD_TEST(PbdLinuxKeyboard, TheReplayKeysReachTheReplay)
{
	using pbd::test::check;
	using namespace pbd::replay_controls;
	namespace pad_bits = pbd::pad_bits;
	const auto word_of = [](Qt::Key key)
	{
		QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier), up(QEvent::KeyRelease, key, Qt::NoModifier);
		pbd::linux_keyboard::observe(&down);
		const auto word = keyboard_word();
		pbd::linux_keyboard::observe(&up);
		return word;
	};
	check(word_of(Qt::Key_Return) == pad_bits::start && word_of(Qt::Key_Space) == pad_bits::start);
	check(word_of(Qt::Key_Right) == pad_bits::right && word_of(Qt::Key_Left) == pad_bits::left);
	check(word_of(Qt::Key_BracketRight) == pad_bits::r1 && word_of(Qt::Key_BracketLeft) == pad_bits::l1);
	check(word_of(Qt::Key_Period) == pad_bits::r2 && word_of(Qt::Key_Comma) == pad_bits::l2);
	check(word_of(Qt::Key_Up) == hud_button && word_of(Qt::Key_Down) == pad_bits::down);
	check(word_of(Qt::Key_A) == 0 && keyboard_word() == 0);
}

PBD_TEST(PbdLinuxKeyboard, AReleaseDropsOnlyTheSymbolHeldAtThatPosition)
{
	using namespace pbd::linux_keyboard;
	using pbd::test::check;
	const auto send = [](QEvent::Type type, int key, unsigned scan)
	{
		QKeyEvent event(type, key, Qt::NoModifier, scan, 0, 0);
		observe(&event);
	};
	for (const unsigned other : {0u, 31u})
	{
		send(QEvent::KeyPress, Qt::Key_A, 30);
		send(QEvent::KeyPress, Qt::Key_A, other);
		send(QEvent::KeyPress, Qt::Key_B, 32);
		send(QEvent::KeyRelease, Qt::Key_B, 30);
		check(pressed("A") && pressed("B"));
		send(QEvent::KeyRelease, Qt::Key_A, other);
		check(!pressed("A") && pressed("B"));
		send(QEvent::KeyRelease, Qt::Key_B, 32);
		check(!pressed("B"));
	}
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
	check(!pbd::linux_keyboard::pressed("É"), "a release that names another character still lets the key go");
	// Many layouts call the right Alt key AltGr.
	const auto alt = scan + 97;
	QKeyEvent alt_down(QEvent::KeyPress, Qt::Key_AltGr, Qt::NoModifier, alt, 0, 0);
	pbd::linux_keyboard::observe(&alt_down);
	check(pbd::linux_keyboard::pressed("Alt Right") && !pbd::linux_keyboard::pressed("Alt Left"));
	QKeyEvent alt_up(QEvent::KeyRelease, Qt::Key_AltGr, Qt::NoModifier, alt, 0, 0);
	pbd::linux_keyboard::observe(&alt_up);
	check(!pbd::linux_keyboard::pressed("Alt Right"));
	QEvent lost(QEvent::FocusOut);
	pbd::linux_keyboard::observe(&lost);
}
#endif
