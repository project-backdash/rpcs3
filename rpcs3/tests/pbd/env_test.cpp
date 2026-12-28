#include "pbd_test.h"

#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <array>
#include <cstdlib>
#include <string>
#include <string_view>

namespace
{
	using pbd::test::check;

	// Sets a variable for this process, or removes it when value is null.
	void put(const char* name, const char* value)
	{
#ifdef _WIN32
		_putenv_s(name, value ? value : "");
#else
		if (value)
			setenv(name, value, 1);
		else
			unsetenv(name);
#endif
	}

	// The environment snapshot of one switch.
	pbd::configuration::environment snapshot_of(std::string_view name)
	{
		const std::array<std::string_view, 1> keys{name};
		return pbd::configuration::environment(keys, [](std::string_view key)
			{
				return pbd::env::find(key);
			}
#ifdef _WIN32
			,
			[](std::string_view key)
			{
				return pbd::env::find_wide(key);
			}
#endif
		);
	}

	bool equals(const char* actual, std::string_view expected)
	{
		return actual && std::string_view(actual) == expected;
	}

#ifdef _WIN32
	bool equals(const wchar_t* actual, std::wstring_view expected)
	{
		return actual && std::wstring_view(actual) == expected;
	}
#endif
} // namespace

PBD_TEST(PbdEnv, ASwitchReadsBackUntilItIsUnset)
{
	put("PBD_ENV_TEST_A", "on");
	check(equals(pbd::env::find("PBD_ENV_TEST_A"), "on"), "A set switch reads back its value");
	put("PBD_ENV_TEST_A", nullptr);
	check(!pbd::env::find("PBD_ENV_TEST_A"), "An unset switch reads as unset");
}

PBD_TEST(PbdEnv, ANameTooLongOrEmptyReadsAsUnset)
{
	const std::string name = "PBD_" + std::string(100, 'X');
	check(!pbd::env::find(name), "A name longer than the lookup buffer reads as unset");
	check(!pbd::env::find({}), "An empty name reads as unset");
}

PBD_TEST(PbdEnv, SeveralValuesArePublishedTogether)
{
	check(pbd::env::set_utf8({{"PBD_GAME_HOST", "one"}, {"PBD_QUIET_WINDOW", "two"}}));
	const auto& before = pbd::configuration::current();
	check(equals(before.find("PBD_GAME_HOST"), "one") && equals(before.find("PBD_QUIET_WINDOW"), "two"));
	// An empty value removes a switch. The reader of the snapshot before keeps its values.
	check(pbd::env::set_utf8({{"PBD_GAME_HOST", ""}, {"PBD_QUIET_WINDOW", ""}}));
	check(!pbd::configuration::current().find("PBD_GAME_HOST") && !pbd::configuration::current().find("PBD_QUIET_WINDOW"));
	check(equals(before.find("PBD_GAME_HOST"), "one"));
	check(!pbd::env::set_utf8({{"OTHER_NAME", "x"}}), "a name that is no switch was set");
}

#ifdef _WIN32
PBD_TEST(PbdEnv, BootWitnessPreservesUnicode)
{
	const auto name = "PBD_ENV_TEST_BOOT";
	check(pbd::env::set_wide(name, L"D:\\Player's \u062a\u062c\u0631\u0628\u0629\u4e2d\u6587\\boot-witness.jsonl"));
	const std::u8string expected = u8"D:\\Player's \u062a\u062c\u0631\u0628\u0629\u4e2d\u6587\\boot-witness.jsonl";
	const auto actual = snapshot_of(name).utf8_path(name);
	check(pbd::env::set_wide(name, L""));
	check(actual == std::string(expected.begin(), expected.end()), "The boot witness uses complete UTF-8 path bytes");
	check(snapshot_of(name).utf8_path(name).empty(), "An unset boot switch stays empty");
}

PBD_TEST(PbdEnv, PathSwitchesKeepUnicodeFolders)
{
	// A folder named in the system code page (e-acute in Windows-1252) and beyond it (Arabic, Chinese), as a user folder can be.
	const auto name = "PBD_ENV_TEST_PATH";
	const std::wstring folder = L"D:\\Games\\Jos\u00e9 \u062a\u062c\u0631\u0628\u0629\u4e2d\u6587\\overlay";
	const std::u8string utf8 = u8"D:\\Games\\Jos\u00e9 \u062a\u062c\u0631\u0628\u0629\u4e2d\u6587\\overlay";
	check(pbd::env::set_wide(name, folder.c_str()));
	const auto set = snapshot_of(name);
	check(pbd::env::path(name).native() == folder && set.path(name).native() == folder, "A path switch keeps every letter of the folder");
	check(set.local_path(name).native() == folder, "A folder on this PC is used whole");
	check(set.utf8_path(name) == std::string(utf8.begin(), utf8.end()), "UTF-8 text keeps every letter");
	check(pbd::env::set_wide(name, L""));
	const auto unset = snapshot_of(name);
	check(unset.local_path(name).empty(), "An unset switch names no folder");
	check(unset.utf8_path(name).empty(), "An unset switch has no text");
}

PBD_TEST(PbdEnv, LocalPathsRefuseSharesAndRelativePaths)
{
	const auto name = "PBD_ENV_TEST_LOCAL";
	for (const wchar_t* value : {L"\\\\server\\share\\overlay", L"//server/share/overlay", L"overlay", L"\\overlay", L"C:overlay"})
	{
		check(pbd::env::set_wide(name, value));
		check(snapshot_of(name).local_path(name).empty(), "Only an absolute folder on this PC is used");
	}
	check(pbd::env::set_wide(name, L"D:/Games/overlay"));
	check(!snapshot_of(name).local_path(name).empty(), "Forward slashes after a drive still name a folder on this PC");
	check(pbd::env::set_wide(name, L""));
}

PBD_TEST(PbdEnv, TextOutsideAsciiReadsBackUnchanged)
{
	_wputenv_s(L"PBD_ENV_TEST_D", L"C:\\Spiele\\\u00dcbung");
	check(equals(pbd::env::find_wide("PBD_ENV_TEST_D"), L"C:\\Spiele\\\u00dcbung"),
		"The wide lookup returns text outside ASCII unchanged");
	_wputenv_s(L"PBD_ENV_TEST_D", L"");
	check(!pbd::env::find_wide("PBD_ENV_TEST_D"), "The wide lookup reads a removed switch as unset");
}

PBD_TEST(PbdEnv, OnlyAPbdNameCanBeSet)
{
	check(pbd::env::set_wide("PBD_ENV_TEST_E", L"new"), "Setting a PBD_ name succeeds");
	check(equals(pbd::env::find_wide("PBD_ENV_TEST_E"), L"new"), "A set switch reads back its value");
	check(equals(pbd::env::find("PBD_ENV_TEST_E"), "new"), "A set switch reads back through the narrow lookup");
	check(pbd::env::set_wide("PBD_ENV_TEST_E", L""), "Clearing a switch succeeds");
	check(!pbd::env::find_wide("PBD_ENV_TEST_E"), "A cleared switch reads as unset");
	check(!pbd::env::set_wide("ENV_TEST_E", L"x"), "Only PBD_ names can be set");
}
#endif

PBD_TEST(PbdEnv, Utf8TextIsKeptAndANulIsRefused)
{
	const auto name = "PBD_ENV_TEST_UTF8";
	const auto text = std::u8string(u8"folder/\u00e9\u062a\u4e2d");
	const std::string value(text.begin(), text.end());
	check(pbd::env::set_utf8(name, value));
	check(pbd::env::read_utf8(name) == value);
	check(pbd::env::to_utf8(pbd::env::path(name)) == value);
	const auto snapshot = snapshot_of(name);
	check(snapshot.read_utf8(name) == value);
	check(pbd::env::set_utf8(name, ""));
	check(!pbd::env::read_utf8(name));
	check(!pbd::env::set_utf8("OTHER_ENV", "x"));
	check(!pbd::env::set_utf8(std::string_view("PBD_BAD\0X", 9), "x"));
	check(!pbd::env::set_utf8(name, std::string_view("x\0y", 3)));
}

#ifdef _WIN32
PBD_TEST(PbdEnv, NativePathCodeUnitsStayExact)
{
	const auto name = "PBD_ENV_TEST_NATIVE";
	const auto value = std::wstring(L"D:\\Games\\") + wchar_t{0xd800} + L"\\overlay";
	check(pbd::env::set_wide(name, value.c_str()));
	check(pbd::env::path(name).native() == value);
	check(pbd::env::set_wide(name, L""));
}
#endif

PBD_TEST(PbdEnv, ASnapshotKeepsTheTextOfItsMoment)
{
	check(pbd::env::set_utf8("PBD_ENV_TEST_NATIVE_TEXT", "before"));
	const auto snapshot = snapshot_of("PBD_ENV_TEST_NATIVE_TEXT");
	check(pbd::env::is(snapshot.find_native("PBD_ENV_TEST_NATIVE_TEXT"), "before"));
	check(pbd::env::set_utf8("PBD_ENV_TEST_NATIVE_TEXT", "after"));
	check(pbd::env::is(pbd::env::find_native("PBD_ENV_TEST_NATIVE_TEXT"), "after"));
	check(pbd::env::set_utf8("PBD_ENV_TEST_NATIVE_TEXT", ""));
}
