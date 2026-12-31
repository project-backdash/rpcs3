// Golden bytes of the JSON strings the emulator writes into the set channel's events, the in-game settings files and the
// replay files' byte fields: the launcher reads all three, so an escaping or spelling change would change what it parses.
#include "pbd_test.h"
#include "release_on_exit.h"

#include "Emu/PBD/core/util/pbd_json.h"

#include <array>
#include <clocale>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

using pbd::test::check;

PBD_TEST(PbdJson, ControlBytesQuotesAndBackslashesAreEscaped)
{
	using pbd::json::quoted;
	check(pbd::json::nullable_quoted(nullptr) == "null");
	check(pbd::json::nullable_quoted("") == quoted(""));
	check(pbd::json::nullable_quoted("\x01\n\t") == quoted("\x01\n\t"));
	check(quoted("") == "\"\"", "empty text is two quotes");
	check(quoted("lobby") == "\"lobby\"", "plain text is only wrapped in quotes");
	check(quoted("a\"b\\c") == "\"a\\\"b\\\\c\"", "quotes and backslashes are escaped with a backslash");
	check(quoted("a\"b\\c\x01") == "\"a\\\"b\\\\c\\u0001\"", "a control byte after escapes is a hex escape");
	check(quoted(std::string_view("\0\x1f", 2)) == "\"\\u0000\\u001f\"", "the first and last control bytes are hex escapes");
	check(quoted("\n\r\t") == "\"\\u000a\\u000d\\u0009\"", "newline, return and tab use hex escapes, not short ones");
	check(quoted(" /\x7f") == "\" /\x7f\"", "space, slash and DEL are copied as they are");
	check(quoted("caf\xc3\xa9 \xe2\x9c\x93") == "\"caf\xc3\xa9 \xe2\x9c\x93\"", "UTF-8 bytes are copied as they are");
	check(quoted("{0.0.0.00000000}.{aaaa}") == "\"{0.0.0.00000000}.{aaaa}\"", "braces in a device id are copied");
}

PBD_TEST(PbdJson, HexDigitsReadBackAsTheirBytes)
{
	using pbd::json::lower_hex;
	using pbd::json::parse_lower_hex;
	using bytes = std::array<std::uint8_t, 4>;
	const bytes sample{0x00, 0x7f, 0xa5, 0xff};
	check(lower_hex(sample) == "007fa5ff", "each byte is two lowercase digits, high digit first");
	check(lower_hex({}).empty(), "no bytes are no digits");
	const auto digits = pbd::json::fixed_hex(std::uint32_t{0x00c0ffee});
	check(std::string_view(digits.data(), digits.size()) == "00c0ffee", "a number keeps its leading zeros");
	bytes read{};
	check(parse_lower_hex("007fa5ff", read) && read == sample, "the digits read back as the same bytes");
	check(parse_lower_hex("", std::span<std::uint8_t>{}), "no digits read back as no bytes");
	for (const auto* text : {"007fa5f", "007fa5ff00", "007FA5FF", "007fa5fg", " 07fa5ff", "007fa5f-", "0x7fa5ff"})
	{
		bytes kept{1, 2, 3, 4};
		check(!parse_lower_hex(text, kept), text);
		check(kept == bytes{1, 2, 3, 4}, "a refused text leaves the bytes as they were");
	}
}

PBD_TEST(PbdJson, MeasurementsUseJsonNumbersOrNull)
{
	using pbd::json::object_writer;
	const std::string before = std::setlocale(LC_NUMERIC, nullptr);
	pbd::test::release_on_exit restore([&]
		{
			std::setlocale(LC_NUMERIC, before.c_str());
		});
	for (const auto* name : {"de_DE.UTF-8", "German_Germany.1252", "fr_FR.UTF-8"})
		if (std::setlocale(LC_NUMERIC, name) && std::string_view(std::localeconv()->decimal_point) == ",")
			break;
	const bool comma = std::string_view(std::localeconv()->decimal_point) == ",";
	const auto text = object_writer{}.fixed("time", 1.5, 2).fixed("missing", std::numeric_limits<double>::infinity(), 1).text();
	restore.finish();
	check(text == R"({"time":1.50,"missing":null})");
	check(object_writer{}.fixed("long", -1.0, 40).text() == R"({"long":-1.)" + std::string(40, '0') + "}");
#ifdef GTEST_SKIP
	if (!comma)
		GTEST_SKIP() << "No comma decimal locale is installed";
#else
	check(comma, "this check requires a comma decimal locale");
#endif
}

PBD_TEST(PbdJson, EachKindOfFieldHasOneSpelling)
{
	using pbd::json::object_writer;
	check(object_writer{}.text() == "{}", "an object with no fields is two braces");
	check(object_writer{}.integer("u", 4294967295u).integer("d", -5).integer("w", std::uint64_t{18446744073709551615u}).boolean("b", true).line() ==
			  "{\"u\":4294967295,\"d\":-5,\"w\":18446744073709551615,\"b\":true}\n",
		"integers print in decimal with a sign only when negative, and a line ends in a newline");
	check(object_writer{}.hex("seed", std::uint32_t{0x1234}).hex("hash", std::uint64_t{0xabcdef}).text() ==
			  "{\"seed\":\"00001234\",\"hash\":\"0000000000abcdef\"}",
		"hex is quoted lowercase, padded to two digits for each byte of the type");
	const std::array<std::uint64_t, 2> pages{0, ~std::uint64_t{0}};
	const std::array<std::uint16_t, 3> raw{0, 7, 65535};
	check(object_writer{}.integer_array("raw", raw).hex_array("pages", pages).integer_array("none", std::array<std::uint32_t, 0>{}).text() ==
			  "{\"raw\":[0,7,65535],\"pages\":[\"0000000000000000\",\"ffffffffffffffff\"],\"none\":[]}",
		"arrays separate their values with commas and an empty one is two brackets");
	check(object_writer{}.fixed("ms", 2.0 / 3.0, 2).string("s", "a\"b").value("v", "null").text() == "{\"ms\":0.67,\"s\":\"a\\\"b\",\"v\":null}",
		"fixed rounds to its digits, a string is quoted and a value is copied as it is");
}

PBD_TEST(PbdJson, ObjectWriterNullsAndSharedFields)
{
	using pbd::json::object_writer;
	check(object_writer{}.boolean("rest", std::optional<bool>{}).boolean("hit", std::optional<bool>{false}).text() == "{\"rest\":null,\"hit\":false}",
		"an optional boolean is null when it is empty");
	check(object_writer{}.integer("move", std::optional<std::uint32_t>{}).integer("c4", std::optional<std::int32_t>{-3}).null("n").text() ==
			  "{\"move\":null,\"c4\":-3,\"n\":null}",
		"an optional integer is null when it is empty and its value otherwise");
	const auto facing = object_writer{}.string("facing", "toward").fixed("yaw_error", 1.24, 1);
	check(object_writer{}.integer("boundary", 7).fields(facing).line() == "{\"boundary\":7,\"facing\":\"toward\",\"yaw_error\":1.2}\n",
		"shared fields follow the fields written before them");
	check(object_writer{}.fields(facing).text() == facing.text(), "shared fields can be the first ones");
	check(object_writer{}.integer("boundary", 7).fields(object_writer{}).text() == "{\"boundary\":7}", "an empty group adds nothing");
}
