#include "pbd_test.h"
#include "custom_catalogue_fixture.h"
#include "test_switches.h"

#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/match/pbd_set_manifest.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <array>
#include <string>

namespace
{
	using namespace pbd::custom_wire;
	using pbd::test::check;
	using pbd::test::custom_table;
	using pbd::test::custom_table_text;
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
	const auto capsule = json::object({{"selection", json::object({{"leftRow", json::number(77)}, {"rightRow", json::number(78)}})},
		{"players", json::array({json::object({{"look", drawn_json(*resolve({3, left}, 77))}}), json::object({})})}});
	check(capsule_matches_tables(capsule, {left, right}));
	check(!capsule_matches_tables(capsule, {right, left}));
}

PBD_TEST(PbdCustomOnline, BothPeersBuildIdenticalCardsFromTheAgreedBytes)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto first = read_table(custom_table_text(custom_table()));
	const auto second = read_table(custom_table_text(custom_table()));
	check(first && second);
	const auto a = resolve({3, *first}, 77), b = resolve({3, *second}, 77);
	check(a == b);
	std::array<u8, blocks_size> saved{};
	check(record_blocks(saved, *unpack(a->value)) == record_blocks(saved, *unpack(b->value)));
	auto unknown = a->value;
	unknown[1] = 0x7f;
	unknown[2] = 0xff;
	check(unpack(unknown));
	check(record_blocks(saved, *unpack(unknown)) == record_blocks(saved, look{77}));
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
