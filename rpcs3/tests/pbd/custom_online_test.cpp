#include "pbd_test.h"
#include "custom_catalogue_fixture.h"
#include "pbd_test_directory.h"
#include "test_switches.h"

#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/match/pbd_set_manifest.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/customs/pbd_custom_look.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
	using namespace pbd::custom_wire;
	using pbd::test::check;
	using pbd::test::custom_table;
	using pbd::test::custom_table_text;

	struct bear_catalogue
	{
		pbd::custom_catalogue::table catalogue = pbd::test::custom_catalogue_fixture;
		pbd::test::custom_catalogue_scope fixture;

		bear_catalogue()
		{
			for (u32 row : {30u, 31u})
			{
				catalogue[row] = catalogue[pbd::test::first_fixture_row];
				catalogue[row].fighter = 11;
				catalogue[row].costume = static_cast<u8>(row - 30);
			}
			pbd::custom_catalogue::detail::installed.table_pointer.store(&catalogue);
		}
	};
} // namespace

PBD_TEST(PbdCustomOnline, TablesAreCanonicalBoundedWholeBlocks)
{
	const auto good = custom_table();
	check(read_table(custom_table_text(good)) == good);
	for (const auto& bad :
		std::array<std::string, 5>{"", custom_table_text(good) + "=", custom_table_text(good) + "\n", custom_table_text(good).substr(1), std::string(160, '/')})
		check(!read_table(bad), bad);
	auto invalid = good;
	invalid[2 * look_bytes + 1] = 0;
	invalid[2 * look_bytes + 2] = 0;
	check(!read_table(custom_table_text(invalid)));
	std::vector<u8> maximum;
	for (u32 block = 0; block < 35; ++block)
		maximum.insert(maximum.end(), good.begin(), good.end());
	check(read_table(custom_table_text(maximum)) == maximum);
	maximum.insert(maximum.end(), good.begin(), good.end());
	check(!read_table(custom_table_text(maximum)));
}

PBD_TEST(PbdCustomOnline, SlotResolutionIsSideLocalAndUnambiguous)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto left = custom_table(), right = custom_table(pbd::test::second_fixture_row, 4);
	check(resolve({3, left}, 77));
	check(!resolve({0, left}, 77) && !resolve({11, left}, 77));
	check(!resolve({3, right}, 77) && !resolve({3, left}, 78));
	auto duplicate = left;
	duplicate.insert(duplicate.end(), left.begin(), left.end());
	check(!resolve({3, duplicate}, 77));
	const auto cards = choices(left, pbd::test::fixture_fighter);
	check(cards[2] && cards[2]->row == 77 && cards[2]->items[0] == 101);
	check(!choices(left, 5)[2]);
	// Two costumes of the same launcher fighter cannot both own one numbered slot.
	auto conflict = left;
	const auto second = pack(look{78, {106, 107, 108, 109}});
	conflict.resize(2 * block_bytes, 0xff);
	std::copy(second.begin(), second.end(), conflict.begin() + block_bytes + 2 * look_bytes);
	const auto ambiguous = choices(conflict, pbd::test::fixture_fighter);
	check(!ambiguous[2] && !ambiguous[slot_count + 2]);
	const auto capsule = json::object({{"selection", json::object({{"leftRow", json::number(77)}, {"rightRow", json::number(78)}})},
		{"players", json::array({json::object({{"look", drawn_json(*resolve({3, left}, 77))}}), json::object({})})}});
	check(capsule_matches_tables(capsule, {left, right}));
	check(!capsule_matches_tables(capsule, {right, left}));
}

// Kuma and Panda have slots of their own in the launcher and share one fighter in the game: rows 30 and 31.
PBD_TEST(PbdCustomOnline, TwoFightersOfOneCellKeepTheirSameNumberedLooks)
{
	const bear_catalogue fixture;
	auto both = custom_table(30, 1);
	const auto kuma_second = custom_table(30, 2), panda = custom_table(31, 1);
	std::copy_n(kuma_second.begin() + look_bytes, look_bytes, both.begin() + look_bytes);
	both.insert(both.end(), panda.begin(), panda.end());
	const auto offered = choices(both, 11);
	const auto count = std::count_if(offered.begin(), offered.end(), [](const auto& look)
		{
			return look.has_value();
		});
	check(count == 3, "each saved look has a card");
	check(offered[0] && offered[0]->row == 30 && offered[1] && offered[1]->row == 30, "Kuma's looks keep their places");
	check(offered.size() == 2 * slot_count && offered[slot_count] && offered[slot_count]->row == 31, "Panda's look with the same number follows");
	// The same row twice in one slot is still no look: the table names no single one.
	both.insert(both.end(), panda.begin(), panda.end());
	check(!choices(both, 11).back() && !choices(both, 11)[slot_count] && choices(both, 11)[0]);
}

PBD_TEST(PbdCustomOnline, ACostumeNeedsTheBytesReadBackAtResourceLoad)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto pick = resolve({3, custom_table()}, 77);
	check(pick);
	const auto worn = shown(*unpack(pick->value));
	const std::array<u8, blocks_size> saved{};
	for (const std::string_view fault : {"none", "save", "write", "readback", "changed", "item", "colour"})
	{
		auto guest = record_blocks(saved, look{77});
		unsigned writes = 0;
		const auto result = apply_record([&](u32 address, u8* bytes, u32 size, bool write)
			{
				const bool stock = address == save_blocks_address(pbd::test::fixture_fighter);
				check(size == blocks_size && (stock || address == record_address(0)));
				const std::string_view step = stock ? "save" : write ? "write" :
			                                                           "readback";
				if (step == fault)
					return false;
				if (write)
				{
					++writes;
					std::copy_n(bytes, size, guest.begin());
				}
				else
				{
					std::copy_n((stock ? saved : guest).begin(), size, bytes);
					if (!stock && fault == "changed")
						bytes[0] ^= 1;
					if (!stock && (fault == "item" || fault == "colour"))
						bytes[catalogue_row(worn.row)->costume * block_size + (fault == "item" ? equipped_offset : colour_offset)] ^= 1;
				}
				return true;
			},
			0, worn);
		const bool skipped = fault == "save" || fault == "write";
		check(writes == (skipped ? 0u : 1u));
		if (skipped)
			check(result == record_result::skipped && guest == record_blocks(saved, look{77}));
		else if (fault == "item" || fault == "colour")
			check(result == record_result::different);
		else if (fault == "readback" || fault == "changed")
			check(result == record_result::unverified);
		else
		{
			check(result == record_result::verified && guest == record_blocks(saved, worn));
			const auto capsule_look = drawn_json(*pick);
			check(read_record(guest, 77) == worn && read_drawn(&capsule_look, 77) == pick);
		}
	}
}

PBD_TEST(PbdCustomOnline, TheShopCannotSavePandaInKumasSlotOrKumaInPandas)
{
	const bear_catalogue fixture;
	pbd::custom_files::customize request;
	for (u32 row : {30u, 31u})
	{
		request.start = look{row};
		check(pbd::custom_files::result(request, "saved", 1, look{row}).find("\"saved\"") != std::string::npos);
		check(pbd::custom_files::result(request, "saved", 1, look{row ^ 1}).find("\"unavailable\"") != std::string::npos);
	}
	request.start = look{77};
	check(pbd::custom_files::result(request, "saved", 1, look{78}).find("\"saved\"") != std::string::npos);
}

// The launcher keeps Panda's pictures as panda-NN.jpg (customLookFiles.ts pictureFile), beside Kuma's of the same slot.
PBD_TEST(PbdCustomOnline, PandasPictureIsReadUnderTheNameTheLauncherGivesIt)
{
	const bear_catalogue fixture;
	const pbd::test::temporary_directory work;
	std::filesystem::create_directories(work.path / "photos");
	const auto photo = [&](const std::string& name, char id)
	{
		std::ofstream(work.path / "photos" / name, std::ios::binary) << "\xff\xd8" << id << "\xff\xd9";
	};
	photo("kuma-01.jpg", 'K');
	photo("panda-01.jpg", 'P');
	const look kuma{30, {101, 102, 103, 104}}, panda{31, {101, 102, 103, 104}};
	const auto entry = [](const look& value)
	{
		return R"({"slot":1,"bytes":")" + pbd::json::lower_hex(pack(value)) + "\"}";
	};
	const auto index = work.path / "picture-looks.json";
	std::ofstream(index, std::ios::binary) << R"({"schema":"pbd-custom-pictures-1","looks":[)" + entry(kuma) + "," + entry(panda) + "]}";
	struct card
	{
		pbd::custom_look::look look;
		std::optional<u32> slot;
		std::shared_ptr<const std::filesystem::path> picture_path;
		std::shared_ptr<const std::vector<u8>> picture;
	};
	std::vector<card> cards{{kuma, 0, {}, {}}, {panda, 0, {}, {}}};
	pbd::custom_files::read_card_pictures(index, cards);
	check(cards[0].picture && (*cards[0].picture)[2] == 'K', "Kuma's card has Kuma's picture");
	check(cards[1].picture && (*cards[1].picture)[2] == 'P', "Panda's card has Panda's picture");
}

PBD_TEST(PbdCustomOnline, BothPeersBuildIdenticalCardsFromTheAgreedBytes)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto first = read_table(custom_table_text(custom_table()));
	const auto second = read_table(custom_table_text(custom_table()));
	check(first && second);
	const auto a = resolve({3, *first}, 77), b = resolve({3, *second}, 77);
	const look expected{77, {104, 101, 103, 102}, {-1, 3, 8}};
	check(a && b && a == b && a->slot == 3 && a->value == pack(expected));
	const auto left = unpack(a->value), right = unpack(b->value);
	check(left && right && *left == expected && *right == expected);
	std::array<u8, blocks_size> saved{};
	check(record_blocks(saved, *left) == record_blocks(saved, *right));
	auto unknown = a->value;
	unknown[1] = 0x7f;
	unknown[2] = 0xff;
	const auto decoded = unpack(unknown);
	check(decoded);
	check(record_blocks(saved, *decoded) == record_blocks(saved, look{77}));
}

PBD_TEST(PbdCustomOnline, ManifestSelectReadsTablesWithoutASecondLocalSwitch)
{
	using namespace pbd::set_channel;
	const auto value = json::object({{"memberId", json::string("one")}, {"name", json::string("One")},
		{"lookTable", json::string(custom_table_text(custom_table()))}});
	fighter selected;
	check(parse_fighter(&value, selected, true));
	check(selected.custom_fields && selected.look_table == custom_table() && !selected.look);
	auto invalid = value;
	invalid.fields.emplace_back("look", drawn_json({3, pack(look{77})}));
	check(parse_fighter(&invalid, selected, true));
	check(selected.look_table.empty() && !selected.look);
}

PBD_TEST(PbdCustomOnline, LocalSwitchRequiresExactlyOneAndAbsentOnlineFieldsStayAbsent)
{
	pbd::test::test_switches switches;
	for (const char* value : {"", "0", "true", "01", "1 "})
	{
		switches.set("PBD_CUSTOM_LOOKS", value);
		check(!enabled());
	}
	switches.set("PBD_CUSTOM_LOOKS", "1");
	check(enabled());
	using namespace pbd::set_channel;
	const auto input = json::object({{"memberId", json::string("one")}, {"name", json::string("One")}});
	fighter selected;
	check(parse_fighter(&input, selected, true));
	check(!selected.custom_fields && !selected.look && selected.look_table.empty());
}

PBD_TEST(PbdCustomOnline, OptionalSegmentSlotsRoundTripAndDefaultToTheOriginalWire)
{
	using namespace pbd::peer_message;
	input_message original;
	original.sync.session = 42;
	original.segment = {4, 60, 2, 40, 3};
	std::array<u8, max_input_bytes> baseline{}, custom{}, again{};
	const auto ordinary = encode_input(original, baseline);
	check(ordinary == 168 && pbd::bytes::load<u32>(baseline, input_head::version) == 14);
	original.segment.look_slot = 3;
	original.segment.prev_look_slot = 7;
	const auto size = encode_input(original, custom);
	check(size == ordinary + 8 && pbd::bytes::load<u32>(custom, input_head::version) == 15);
	input_message decoded;
	check(read_input({custom.data(), size}, 1, 42, decoded) == input_check::valid && decoded == original);
	original.segment.look_slot = original.segment.prev_look_slot = 0;
	check(encode_input(original, again) == ordinary && again == baseline);
	check(read_input({baseline.data(), ordinary}, 1, 42, decoded) == input_check::valid);
	check(decoded.segment.look_slot == 0 && decoded.segment.prev_look_slot == 0);
}

// Setup may end without a costume catalogue, and stock costumes still work. When the opponent owns custom looks both PCs
// write the default costumes again at each load, and both must hold the same bytes.
PBD_TEST(PbdCustomOnline, ADefaultCostumeIsWrittenWithoutACatalogue)
{
	using namespace pbd::custom_look;
	using pbd::test::check;
	std::array<u8, blocks_size> save{};
	for (u32 i = 0; i < save.size(); ++i)
		save[i] = static_cast<u8>(i * 7 + 3);
	const auto load = [&](record_result& result)
	{
		// The select has just filled the record from the save.
		auto record = save;
		result = apply_record([&](u32 address, u8* bytes, u32 size, bool write)
			{
				check(size == blocks_size && (!write || address == record_address(1)));
				if (write)
					std::copy_n(bytes, size, record.begin());
				else
					std::copy_n((address == record_address(1) ? record : save).begin(), size, bytes);
				return true;
			},
			1, look{pbd::test::first_fixture_row});
		return record;
	};
	record_result with{}, without{};
	std::array<u8, blocks_size> there{};
	{
		const pbd::test::custom_catalogue_scope fixture;
		there = load(with);
	}
	check(!pbd::custom_catalogue::current());
	const auto here = load(without);
	check(with == record_result::verified && without == record_result::verified, "the PC without a catalogue wrote no costume");
	check(here == there, "the two PCs hold the same record");
}
