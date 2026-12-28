// The small helpers of core/util, against values their formats fix.
#include "pbd_test.h"

#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

using pbd::test::check;

namespace
{
	template <typename Hash>
	auto hash_of(std::string_view text)
	{
		Hash hash;
		for (const char byte : text)
			hash.add_byte(static_cast<std::uint8_t>(byte));
		return hash.value();
	}
} // namespace

PBD_TEST(PbdUtil, Fnv1aGivesThePublishedValues)
{
	check(hash_of<pbd::fnv1a32>("") == 0x811c9dc5u && hash_of<pbd::fnv1a32>("foobar") == 0xbf9cf968u);
	check(hash_of<pbd::fnv1a64>("") == 0xcbf29ce484222325ull && hash_of<pbd::fnv1a64>("foobar") == 0x85944171f73967e8ull);

	constexpr std::array<std::uint8_t, 4> bytes{0x78, 0x56, 0x34, 0x12};
	pbd::fnv1a32 whole, parts, lowest_first;
	whole.add_word(0x12345678u);
	parts.add_bytes(bytes);
	lowest_first.add_little_endian(0x12345678u);
	check(whole.value() == 0x6638ba87u && parts.value() == 0xa3649785u, "a word taken whole is not its four bytes");
	check(lowest_first.value() == parts.value());
	pbd::fnv1a64 wide;
	wide.add_word(0x12345678u);
	check(wide.value() == 0xa3b5f56b08296d07ull, "nor with 64 bits");

	pbd::fnv1a32 more(whole.value());
	more.add_byte(1);
	whole.add_byte(1);
	check(more.value() == whole.value(), "a hash goes on from another's value");
}

PBD_TEST(PbdUtil, Base64HasOneTextForEachByteSequence)
{
	using pbd::base64::alphabet;
	using pbd::base64::decode;
	using pbd::base64::encode;
	using bytes = std::vector<std::uint8_t>;
	const bytes last_digits{0xfb, 0xff, 0xbf};
	check(encode(last_digits, alphabet::url) == "-_-_" && encode(last_digits, alphabet::standard) == "+/+/");
	check(decode("-_-_", alphabet::url) == last_digits && decode("+/+/", alphabet::standard) == last_digits);
	check(!decode("-_-_", alphabet::standard) && !decode("+/+/", alphabet::url), "each alphabet refuses the other's last two characters");
	const std::string_view word = "foobar";
	const std::array<std::string_view, 7> texts{"", "Zg", "Zm8", "Zm9v", "Zm9vYg", "Zm9vYmE", "Zm9vYmFy"};
	for (std::size_t size = 0; size < texts.size(); ++size)
	{
		const bytes some(word.begin(), word.begin() + size);
		check(encode(some, alphabet::url) == texts[size] && decode(texts[size], alphabet::url) == some, texts[size]);
	}
	for (const auto text : {"NBI=", "NB I", "N", "NBIAA", "NBJ", "NR"})
		check(!decode(text, alphabet::url), "padding, a space, a length no bytes give, and unused bits that are set");
}
