#include "pbd_test.h"
#include "test_switches.h"
#include "failing_allocations.h"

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

	// Whether the host has the variable, asked without the code under test.
	bool in_host(const char* name)
	{
#ifdef _WIN32
		std::size_t size = 0;
		return getenv_s(&size, nullptr, 0, name) == 0 && size != 0;
#else
		return std::getenv(name) != nullptr;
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
	const std::string name = "PBD_" + std::string(pbd::env::detail::key_capacity - 4, 'X');
	const auto fits = name.substr(0, name.size() - 1);
	const auto reads = [](const std::string& key)
	{
		put(key.c_str(), "set");
		const bool present = in_host(key.c_str());
		const bool found = equals(pbd::env::find(key), "set");
		put(key.c_str(), nullptr);
		check(present, "the host must have the switch");
		return found;
	};
	check(reads(fits) && !reads(name), "only the name that fits with its terminator reads back");
	check(!pbd::env::find({}), "An empty name reads as unset");
}

PBD_TEST(PbdEnv, AConcurrentAnswerForTheSameSnapshotIsKept)
{
	static pbd::configuration::decoded_switch<int> cache;
	pbd::configuration::capture();
	const auto& value = cache.get([&](const auto&)
		{
			// Publish a competing answer between the outer read and its compare and exchange.
			cache.get([](const auto&)
				{
					return 1;
				});
			return 2;
		});
	check(value == 1);
}

PBD_TEST(PbdEnv, RepeatedHeldBootsReuseSnapshotsAndBorrowedAnswers)
{
	using namespace pbd::configuration;
	pbd::test::test_switches restore{{"PBD_GAME_HOST", "first"}};
	// Restore boot() as well as the process environment when the test leaves.
	struct restore_boot
	{
		const environment* saved;
		~restore_boot()
		{
			detail::published.boot.store(saved, std::memory_order_release);
		}
	} restore_boot_state{detail::published.boot.load(std::memory_order_acquire)};
	static decoded_switch<std::string> cached;
	auto name = [](const environment& e)
	{
		return std::string(e.find("PBD_GAME_HOST"));
	};
	const auto* first = &capture_boot();
	const auto* first_answer = &cached.get(name);
	check(pbd::env::set_utf8("PBD_GAME_HOST", "second"));
	const auto* second = &current();
	const auto* second_answer = &cached.get(name);
	check(first != second && first_answer != second_answer && &boot() == first);
	for (unsigned i = 0; i < 256; ++i)
	{
		const bool a = i % 2 == 0;
		check(pbd::env::set_utf8("PBD_GAME_HOST", a ? "first" : "second"));
		check(&capture_boot() == (a ? first : second) && &capture() == &boot());
		check(&cached.get(name) == (a ? first_answer : second_answer));
	}
	check(*first_answer == "first" && *second_answer == "second" && equals(first->find("PBD_GAME_HOST"), "first"));
}

PBD_TEST(PbdEnv, SeveralValuesArePublishedTogether)
{
	pbd::test::test_switches restore{{"PBD_GAME_HOST", std::nullopt}, {"PBD_QUIET_WINDOW", std::nullopt}};
	check(pbd::env::set_utf8({{"PBD_GAME_HOST", "one"}, {"PBD_QUIET_WINDOW", "two"}}));
	check(!pbd::env::set_utf8({{"PBD_GAME_HOST", "changed"}, {"Z_INVALID", "bad"}}));
	check(pbd::env::read_utf8("PBD_GAME_HOST") == "one");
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

PBD_TEST(PbdEnv, PartialSetupRestoresEarlierSwitchesEvenAfterACaptureFailure)
{
	using pbd::test::test_switches;
	const test_switches baseline{{"PBD_GAME_HOST", "old"}, {"PBD_QUIET_WINDOW", "old"}};
	for (const bool after_store : {false, true})
	{
		static bool fail_after;
		fail_after = after_store;
		bool failed = false;
		try
		{
			test_switches changed({{"PBD_GAME_HOST", "new"}, {"PBD_QUIET_WINDOW", "new"}},
				[](const char* name, const test_switches::value& text)
				{
					const bool second = std::string_view(name) == "PBD_QUIET_WINDOW";
					if (second && !fail_after && text == "new")
						throw std::bad_alloc{};
					put(name, text->c_str());
					if (second)
						throw std::bad_alloc{};
					pbd::configuration::capture();
					return true;
				});
		}
		catch (const std::bad_alloc&)
		{
			failed = true;
		}
		check(failed && pbd::env::read_utf8("PBD_GAME_HOST") == "old" && pbd::env::read_utf8("PBD_QUIET_WINDOW") == "old");
		check(equals(pbd::configuration::current().find("PBD_QUIET_WINDOW"), "old"));
	}
}

#ifdef _WIN32
PBD_TEST(PbdEnv, AFailedWideSnapshotReportsFailure)
{
	const pbd::test::test_switches baseline{{"PBD_GAME_HOST", "before"}};
	bool published = false;
	{
		const pbd::test::failing_allocations fail;
		published = pbd::env::set_wide("PBD_GAME_HOST", L"after");
	}
	check(!published && equals(pbd::configuration::current().find("PBD_GAME_HOST"), "before"));
}
#endif
