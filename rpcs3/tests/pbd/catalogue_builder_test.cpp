#include "pbd_test.h"
#include "Emu/PBD/core/customs/pbd_catalogue_builder.h"

#include "Emu/PBD/emulator/customs/pbd_catalogue_profile.h"

#include <chrono>
#include <filesystem>
#include <fstream>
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

	buffer container(word pattern, std::initializer_list<std::pair<std::string, buffer>> files)
	{
		buffer data(16);
		data[0] = 'P';
		data[1] = 'A';
		data[2] = 'C';
		data[3] = 1;
		std::size_t header = 16;
		for (const auto& file : files)
			header += 12 + (file.first.size() + 4) / 4 * 4;
		le(data, 8, static_cast<word>(header));
		le(data, 12, static_cast<word>(files.size()));
		data.resize(header);
		std::size_t at = 16;
		for (const auto& [name, body] : files)
		{
			const auto size = 8 + (name.size() + 4) / 4 * 4;
			le(data, at, static_cast<word>(size));
			std::copy(name.begin(), name.end(), data.begin() + at + 4);
			le(data, at + size - 4, static_cast<word>(data.size()));
			le(data, at + size, static_cast<word>(body.size()));
			at += size + 4;
			data.insert(data.end(), body.begin(), body.end());
		}
		for (std::size_t i = 16; i < header; ++i)
			data[i] ^= static_cast<std::uint8_t>(pattern >> (24 - (i % 4) * 8));
		return data;
	}

	buffer synthetic(word pattern, word id = 93, bool short_list = false)
	{
		buffer item{'P', 'A', 'N', 'T', 'E', 'R', 'A', 0};
		item.resize(0x9c);
		le(item, 8, id);
		le(item, 12, 4);
		le(item, 16, 2);
		const auto group = container(pattern, {{"obj.iif", item}});
		const auto parts = container(pattern, {{"demo_uppers.pac", group}});
		buffer lists{3, 0, 0, 0};
		for (word count : {2u, 5u, 1u})
		{
			auto at = lists.size();
			lists.resize(at + 8 + count * 36);
			le(lists, at + 4, count);
		}
		if (short_list)
			lists.pop_back();
		const auto populated = container(pattern, {{"demo_parts.pac", parts}, {"demo_col.sel", lists}});
		const auto empty = container(pattern, {{"blank_col.sel", {}}});
		buffer packed(4 + row_count * 8);
		le(packed, 0, row_count);
		for (unsigned i = 0; i < row_count; ++i)
		{
			const auto& row = i == 12 ? populated : empty;
			le(packed, 4 + i * 8, static_cast<word>(packed.size()));
			le(packed, 8 + i * 8, static_cast<word>(row.size()));
			packed.insert(packed.end(), row.begin(), row.end());
		}
		return packed;
	}
} // namespace

PBD_TEST(CatalogueBuilder, AllPositionsAndEveryListComeFromTheInput)
{
	for (word pattern : {0x24681357u, 0x369abe21u})
	{
		auto packed = synthetic(pattern);
		auto file = builder::build(packed, pattern);
		check(file.has_value());
		std::array<std::uint8_t, pairs_size> pairs{};
		auto rows = parse(*file, pairs);
		check(rows.has_value());
		for (std::size_t i = 0; i < row_count; ++i)
		{
			row expected{};
			if (i == 12)
			{
				expected.dressable = true;
				expected.items[2][1] = 1ull << 29;
				expected.colours = {2, 5, 1};
			}
			check((*rows)[i] == expected);
		}
		check(!builder::build(packed, pattern ^ 1));
	}
}

PBD_TEST(CatalogueBuilder, IncompleteOrMisplacedRecordsCannotBecomeEmptyRows)
{
	constexpr word pattern = 0x31527394;
	check(!builder::build(synthetic(pattern, 128), pattern));
	check(!builder::build(synthetic(pattern, 2, true), pattern));
	auto packed = synthetic(pattern);
	packed.pop_back();
	check(!builder::build(packed, pattern));
	packed.push_back(0);
	le(packed, 4, 0xfffffff0);
	check(!builder::build(packed, pattern));
	le(packed, 0, row_count - 1);
	check(!builder::build(packed, pattern));
}

PBD_TEST(CatalogueBuilder, InputsVaryWithTheLocalImageAndSector)
{
	for (word value : {0xa35be672u, 0x1345ae78u})
	{
		const word high = (15u << 26) | (6u << 21) | (value >> 16);
		const word low = (24u << 26) | (6u << 21) | (6u << 16) | (value & 65535);
		check(builder::header_pattern(high, low) == value);
		check(!builder::header_pattern(high, low ^ (1u << 16)));
		check(!builder::header_pattern(0, low));
		buffer bytes(2051);
		builder::transform(bytes, value);
		check(bytes[0] == (value & 255) && bytes[3] == (value >> 24));
		check(bytes[4] == ((value * 5 + 3) & 255));
		check(std::equal(bytes.begin(), bytes.begin() + 3, bytes.begin() + 2048));
		builder::transform(bytes, value);
		check(bytes == buffer(2051));
	}
}

PBD_TEST(CatalogueBuilder, OnlyTheLiveFirstRunVsAttemptCanCreateAList)
{
	check(builder::requested("vs", "vs", "attempt", true, true, false));
	check(!builder::requested("practice", "vs", "attempt", true, true, false));
	check(!builder::requested("vs", "practice", "attempt", true, true, false));
	check(!builder::requested("vs", "vs", "", true, true, false));
	check(!builder::requested("vs", "vs", "attempt", false, true, false));
	check(!builder::requested("vs", "vs", "attempt", true, false, false));
	check(!builder::requested("vs", "vs", "attempt", true, true, true));
}

PBD_TEST(CatalogueBuilder, TheMemberHasToFitInTheOpenedArchive)
{
	buffer descriptor(28);
	pbd::code_digest::put_big_endian(descriptor.data(), 3);
	pbd::code_digest::put_big_endian(descriptor.data() + 4, 127);
	pbd::code_digest::put_big_endian(descriptor.data() + 8, 512);
	pbd::code_digest::put_big_endian(descriptor.data() + 20, 98765);
	check(!builder::member(descriptor, 3 * 2048 + 126));
	const auto entry = builder::member(descriptor, 3 * 2048 + 127);
	check(entry.has_value());
	check(entry->offset == 3 * 2048 && entry->stored == 127 && entry->expanded == 512 && entry->initial == 98765);
	pbd::code_digest::put_big_endian(descriptor.data(), 1u << 21);
	check(!builder::member(descriptor, 3 * 2048 + 127));
	descriptor.pop_back();
	check(!builder::member(descriptor, 1ull << 42));
}

PBD_TEST(CatalogueBuilder, ARegularBootRepairsOnlyItsProfileFile)
{
	namespace fs = std::filesystem;
	struct scratch
	{
		fs::path root = fs::canonical(fs::temp_directory_path()) /
		                ("pbd-catalogue-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

		~scratch()
		{
			std::error_code ec;
			fs::remove_all(root, ec);
		}
	} profile;
	const auto candidate = profile.root;
	if (!fs::create_directory(candidate))
	{
		profile.root.clear();
		check(false);
	}
	const auto folder = profile.root / "custom-catalogue";
	const auto path = folder / "catalogue.bin";
	builder::result sample{};
	sample.back() = 42;
	unsigned calls = 0;
	const auto generate = [&]
	{
		++calls;
		return sample;
	};
	check(!repair_profile(profile.root / "catalogue.bin", generate));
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
	const auto outside = profile.root / "other";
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
