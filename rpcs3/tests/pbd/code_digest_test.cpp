#include "pbd_test.h"
#include "Emu/PBD/core/game/pbd_code_digest.h"

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <utility>

namespace
{
	namespace digest = pbd::code_digest;
	using pbd::test::check;

	// Four invented words and the SHA-256 of their big-endian bytes.
	constexpr digest::site<4> stand_in{{0x100, 0x200, 0x300, 0x400}, digest::parse("2f21cd8e2c3d714b8e4393752a266b17a96efa639b8e22a0b6bbf81dde89f923")};

	struct memory
	{
		std::map<std::uint32_t, std::uint32_t> words{{0x100, 0x01234567}, {0x200, 0x89abcdef}, {0x300, 0x11223344}, {0x400, 0x55667788}};
		bool read(std::uint32_t address, std::uint32_t& out) const
		{
			const auto found = words.find(address);
			if (found == words.end())
				return false;
			out = found->second;
			return true;
		}
		bool matches(const digest::site<4>& code) const
		{
			return digest::matches(code, [this](std::uint32_t address, std::uint32_t& out)
				{
					return read(address, out);
				});
		}
	};
} // namespace

PBD_TEST(PbdCodeDigest, HashesTheStandardVector)
{
	const std::array<std::uint8_t, 3> abc{'a', 'b', 'c'};
	check(digest::of(abc) == digest::parse("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "SHA-256 of \"abc\"");
	check(digest::matches(abc, digest::of(abc)) && !digest::matches(abc, stand_in.sha256));
}

PBD_TEST(PbdCodeDigest, AcceptsExactlyTheWordsItWasMadeFrom)
{
	const memory good;
	check(good.matches(stand_in), "the words the digest was made from");
	// Every word compare the digest replaces: each single-bit change of any word is refused, as a compare refuses it.
	for (const std::uint32_t address : stand_in.addresses)
		for (std::uint32_t bit = 0; bit < 32; ++bit)
		{
			memory changed = good;
			changed.words[address] ^= 1u << bit;
			check(!changed.matches(stand_in), "a changed word");
		}
	memory swapped = good;
	std::swap(swapped.words[0x100], swapped.words[0x200]);
	check(!swapped.matches(stand_in), "the words in the other order");
	check(swapped.matches({{0x200, 0x100, 0x300, 0x400}, stand_in.sha256}), "the order is the site's, not the addresses'");
	check(swapped.matches({{0x100, 0x200, 0x300, 0x400}, digest::parse("71f44309072c912435d1ee6e95a0e339cdec4810c956908d7be750afb8775b5e")}));
}

PBD_TEST(PbdCodeDigest, RefusesWhatCannotBeRead)
{
	for (const std::uint32_t address : stand_in.addresses)
	{
		memory unmapped;
		unmapped.words.erase(address);
		check(!unmapped.matches(stand_in), "an unreadable word");
	}
	const memory good;
	const auto read = [&](std::uint32_t address, std::uint32_t& out)
	{
		return good.read(address, out);
	};
	check(!digest::words_match(std::span<const std::uint32_t>{}, stand_in.sha256, read), "no words");
	for (std::size_t count = 1; count < 4; ++count)
	{
		const std::array<std::uint8_t, 12> zero{};
		const auto hash = digest::of(std::span{zero}.first(count * 4));
		check(!digest::words_match(std::span{stand_in.addresses}.first(count), hash,
				  [](std::uint32_t, std::uint32_t& value)
				  {
					  value = 0;
					  return true;
				  }),
			"too few words even with a matching digest");
	}
	const std::array<std::uint32_t, digest::max_words + 1> too_many{};
	check(!digest::words_match(too_many, stand_in.sha256, read), "more words than a check reads");
	check(digest::words_match({0x100, 0x200, 0x300, 0x400}, stand_in.sha256, read), "addresses known only at the call");
}

PBD_TEST(PbdCodeDigest, RememberedWordKeepsOnlyAMatch)
{
	digest::remembered_word<4> watch{stand_in.sha256};
	constexpr std::array<std::uint32_t, 4> words{0x01234567, 0x89abcdef, 0x11223344, 0x55667788};
	check(!watch.matches({}) && watch.matches(words) && watch.matches(words));
	for (std::size_t index = 0; index < words.size(); ++index)
		for (std::uint32_t bit = 0; bit < 32; ++bit)
		{
			auto changed = words;
			changed[index] ^= 1u << bit;
			check(!watch.matches(changed), "a changed word after a match");
		}
	check(watch.matches(words));
}
