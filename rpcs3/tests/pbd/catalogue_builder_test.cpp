#include "pbd_test_directory.h"
#include "Emu/PBD/core/customs/pbd_catalogue_builder.h"
#include "Emu/PBD/emulator/customs/pbd_catalogue_profile.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <span>
#include <utility>
#include <vector>

namespace
{
	using namespace pbd::custom_catalogue;
	using pbd::test::check;
	using buffer = std::vector<std::uint8_t>;
	using word = std::uint32_t;

	void le(buffer& data, std::size_t at, word value)
	{
		for (unsigned i = 0; i < 4; ++i)
			data.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
	}

	buffer item(word id, word part = 4, word costumes = 2)
	{
		buffer record{'P', 'A', 'N', 'T', 'E', 'R', 'A', 0};
		record.resize(0x98 + 4 * std::popcount(costumes));
		le(record, 8, id);
		le(record, 12, part);
		le(record, 16, costumes);
		return record;
	}

	buffer colours(std::initializer_list<word> counts)
	{
		buffer record{3, 0, 0, 0};
		for (const word count : counts)
		{
			const auto at = record.size();
			record.resize(at + 8 + count * 36);
			le(record, at + 4, count);
		}
		return record;
	}

	// Row 12 holds `records` between bytes that belong to no record; every other row holds only such bytes.
	buffer pack(std::initializer_list<buffer> records)
	{
		const buffer other(20, 0x5a);
		buffer row = other;
		for (const auto& record : records)
		{
			row.insert(row.end(), record.begin(), record.end());
			row.insert(row.end(), other.begin(), other.end());
		}
		buffer data(builder::directory_size);
		le(data, 0, row_count);
		for (unsigned i = 0; i < row_count; ++i)
		{
			const auto& body = i == 12 ? row : other;
			le(data, 4 + i * 8, static_cast<word>(data.size()));
			le(data, 8 + i * 8, static_cast<word>(body.size()));
			data.insert(data.end(), body.begin(), body.end());
		}
		return data;
	}

	// Guest memory holding `pack` behind the game's buffer table.
	struct guest
	{
		static constexpr word table = 0x40001000, address = 0x20005000;
		std::map<word, buffer> memory;

		explicit guest(buffer pack)
		{
			memory[pbd::game_address::resource_buffers] = big(table);
			memory[table + 4 * pbd::game_address::costume_pack_buffer] = big(address);
			memory[address] = std::move(pack);
		}
		static buffer big(word value)
		{
			buffer bytes(4);
			pbd::bytes::put_be32(bytes.data(), value);
			return bytes;
		}
		buffer read() const
		{
			return builder::loaded_pack([&](word from, std::span<std::uint8_t> out)
				{
					const auto found = memory.find(from);
					if (found == memory.end() || found->second.size() < out.size())
						return false;
					std::copy_n(found->second.begin(), out.size(), out.begin());
					return true;
				});
		}
	};
} // namespace

PBD_TEST(PbdCatalogueBuilder, EveryItemAndColourListOfARowComesFromThePack)
{
	// The signature also opens tables that are no item: one has a size where an item has its number.
	const auto file = builder::build(pack({item(484, 2, 156), item(93), item(7, 1, 7), colours({2, 5, 1})}));
	check(file.has_value());
	const std::array<std::uint8_t, pairs_size> pairs{};
	const auto rows = parse(*file, pairs);
	check(rows.has_value());
	for (std::size_t i = 0; i < row_count; ++i)
	{
		row expected{};
		if (i == 12)
		{
			expected.dressable = true;
			expected.items[0][0] = 1ull << 7;
			expected.items[2][1] = 1ull << 29;
			expected.colours = {2, 5, 1};
		}
		check((*rows)[i] == expected);
	}
}

PBD_TEST(PbdCatalogueBuilder, ARowThatContradictsItselfGivesNoFile)
{
	const auto lists = colours({2, 5, 1});
	check(builder::build(pack({item(2), lists})).has_value());
	check(!builder::build(pack({item(2)})), "items without colours");
	check(!builder::build(pack({item(2), item(2, 8), lists})), "one number on two items");
	check(!builder::build(pack({lists, item(2), lists})), "two colour records");
	check(!builder::build(pack({item(2), colours({2, 33, 1})})), "a colour list over the limit");
}

PBD_TEST(PbdCatalogueBuilder, ARowOutsideThePackGivesNoFile)
{
	const auto whole = pack({item(2), colours({2, 5, 1})});
	auto data = whole;
	data.pop_back();
	check(!builder::build(data));
	data = whole;
	le(data, 4, 0xfffffff0);
	check(!builder::build(data));
	data = whole;
	le(data, 4, builder::directory_size - 4);
	check(!builder::build(data), "a row inside the directory");
	data = whole;
	le(data, 0, row_count - 1);
	check(!builder::build(data));
	check(!builder::build(builder::view(whole).first(builder::directory_size - 1)));
	check(!builder::build({}));
}

PBD_TEST(PbdCatalogueBuilder, ThePackIsReadThroughTheGamesBufferTable)
{
	const auto whole = pack({item(2), colours({2, 5, 1})});
	check(guest(whole).read() == whole);

	auto longer = whole;
	longer.resize(whole.size() + 64);
	check(guest(longer).read() == whole, "the directory gives the pack's size");
}

PBD_TEST(PbdCatalogueBuilder, APackThatIsNotLoadedIsNotRead)
{
	const auto whole = pack({item(2), colours({2, 5, 1})});
	for (const word missing : {pbd::game_address::resource_buffers, guest::table + 4 * pbd::game_address::costume_pack_buffer, guest::address})
	{
		guest game(whole);
		game.memory.erase(missing);
		check(game.read().empty());
	}
	guest empty_slot(whole);
	empty_slot.memory[guest::table + 4 * pbd::game_address::costume_pack_buffer] = guest::big(0);
	check(empty_slot.read().empty());

	check(guest(buffer(whole.size())).read().empty(), "a buffer the game has not filled");
	auto partial = whole;
	partial.pop_back();
	check(guest(partial).read().empty());
	auto oversized = whole;
	le(oversized, builder::directory_size - 4, builder::largest_pack);
	check(guest(oversized).read().empty());
}

PBD_TEST(PbdCatalogueBuilder, ARegularBootRepairsOnlyItsProfileFile)
{
	namespace fs = std::filesystem;
	const pbd::test::temporary_directory profile;
	const auto folder = profile.path / "custom-catalogue";
	const auto path = folder / "catalogue.bin";
	builder::result sample{};
	sample.back() = 42;
	unsigned calls = 0;
	const auto generate = [&]
	{
		++calls;
		return sample;
	};
	check(!repair_profile(profile.path / "catalogue.bin", generate));
	check(!repair_profile(folder / "other.bin", generate));
	check(!repair_profile("custom-catalogue/catalogue.bin", generate));
	check(calls == 0);
	check(repair_profile(path, generate));
	check(calls == 1 && fs::file_size(path) == sample.size());
	{
		std::ifstream input(path, std::ios::binary);
		builder::result data{};
		check(input.read(reinterpret_cast<char*>(data.data()), data.size()) && data == sample);
	}
	std::ofstream(path, std::ios::binary | std::ios::trunc) << "short";
	check(repair_profile(path, generate));
	check(calls == 2 && fs::file_size(path) == sample.size());
	check(fs::remove(path));
	check(fs::create_directory(path));
	check(!repair_profile(path, generate));
	check(calls == 2);
#ifndef _WIN32
	check(fs::remove(path));
	const auto outside = profile.path / "other";
	check(fs::create_directory(outside));
	fs::create_symlink(outside / "file", path);
	check(!repair_profile(path, generate));
	check(!fs::exists(outside / "file") && fs::remove(path));
	check(fs::remove(folder));
	fs::create_directory_symlink(outside, folder);
	check(!repair_profile(path, generate));
	check(calls == 2 && fs::is_empty(outside));
#endif
}

#ifndef _WIN32
// A home folder reached through a link (/home -> /var/home, or a home moved to another disk) is an ordinary PC.
PBD_TEST(PbdCatalogueBuilder, AProfileReachedThroughALinkIsRepairedToo)
{
	namespace files = std::filesystem;
	using namespace pbd::custom_catalogue;
	using pbd::test::check;
	const pbd::test::temporary_directory disk;
	const auto real = disk.path / "real", home = disk.path / "home";
	check(files::create_directory(real));
	files::create_directory_symlink(real, home);
	const auto generate = []
	{
		return builder::result{};
	};
	check(repair_profile(home / "custom-catalogue" / "catalogue.bin", generate), "the costume catalogue was not rebuilt");
	check(files::file_size(real / "custom-catalogue" / "catalogue.bin") == file_size);
	// A link in place of the folder itself is still refused.
	files::remove_all(real / "custom-catalogue");
	files::create_directory(disk.path / "other");
	files::create_directory_symlink(disk.path / "other", real / "custom-catalogue");
	check(!repair_profile(home / "custom-catalogue" / "catalogue.bin", generate) && files::is_empty(disk.path / "other"));
}
#endif
