#include "pbd_test.h"
#include "failing_allocations.h"
#include "custom_catalogue_fixture.h"

#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/match/pbd_set_manifest.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

using pbd::test::check;
using pbd::test::custom_table_text;

PBD_TEST(PbdCustomWire, PackedItemsAndColoursMatchTheLauncher)
{
	const pbd::test::custom_catalogue_scope fixture;
	using namespace pbd::custom_wire;
	const look wanted{77, {101, 102, 103, 104}, {-1, 3, 11}};
	const auto encoded = pack(wanted);
	check(unpack(encoded) == wanted);
	const auto entry = drawn_json({10, encoded});
	check(pbd::json::is(entry.find("bytes"), "4d0065006600670068ff030b"));
	check(read_drawn(&entry, 77) == drawn{10, encoded});
	check(!read_drawn(&entry, 78));
	for (const auto invalid :
		{"4D0065006600670068ff030b", "4d0065006600670068ff030", "4d0000006600670068ff030b", "4d8000006600670068ff030b", "4d0065006600670068ff0c0b"})
	{
		const auto bad = json::object({{"slot", json::number(1)}, {"bytes", json::string(invalid)}});
		check(!read_drawn(&bad, 77));
	}
	for (const u32 slot : {0u, 11u})
	{
		const auto bad = drawn_json({slot, encoded});
		check(!read_drawn(&bad, 77));
	}
	const auto absent = pack(look{77, {127, no_item, no_item, no_item}});
	check(unpack(absent) && shown(*unpack(absent)) == look{77});
}

PBD_TEST(PbdCustomWire, TablesAreBoundedCanonicalAndUnambiguous)
{
	using namespace pbd::custom_wire;
	std::vector<u8> data(block_bytes, 0xff);
	const auto encoded = pack({77, {101, 102, 103, 104}, {-1, 3, 11}});
	std::copy(encoded.begin(), encoded.end(), data.begin() + look_bytes * 9);
	const auto text = custom_table_text(data);
	check(read_table(text) == data);
	check(resolve(pick{10, data}, 77) == drawn{10, encoded} && !resolve(pick{10, data}, 78));
	check(!resolve(pick{1, data}, 77));
	bool stock;
	{
		pbd::test::failing_allocations fail;
		stock = !resolve(0, data, 77);
	}
	check(stock);
	check(!read_table(text + "=") && !read_table(" " + text) && !read_table(text.substr(1)) && !read_table(""));
	check(!read_table(std::string(160, '/')));
	auto bad = text;
	bad[0] = '-';
	check(!read_table(bad));
	const auto first = data;
	data.insert(data.end(), first.begin(), first.end());
	const auto duplicate = read_table(custom_table_text(data));
	check(duplicate && !resolve(pick{10, *duplicate}, 77));
	data.resize(maximum_bytes, 0xff);
	for (std::size_t at = 0; at < data.size(); at += block_bytes)
		std::copy(encoded.begin(), encoded.end(), data.data() + at);
	check(read_table(custom_table_text(data)));
	data.resize(maximum_bytes + block_bytes, 0xff);
	check(!read_table(custom_table_text(data)));
}

PBD_TEST(PbdCustomWire, FixedFightersReadOnlyTheirWornLookAndDefaultOnInvalidData)
{
	using namespace pbd::set_channel;
	const std::string head = R"({"memberId":"one","name":"One","character":{"id":"lili","row":77})";
	const auto read = [&](std::string_view extra)
	{
		const auto value = json_parser(head + std::string(extra) + "}").parse();
		check(value.value);
		fighter out;
		check(parse_fighter(&*value.value, out));
		return out;
	};
	check(!read("").look);
	const auto chosen = read(R"(,"look":{"slot":3,"bytes":"4d0065006600670068ff030b"})");
	check(chosen.look && chosen.look->slot == 3 && pbd::custom_wire::unpack(chosen.look->value)->items[3] == 104);
	for (const auto bad : {R"(,"look":{"slot":3,"bytes":"4e0065006600670068ff030b"})", R"(,"look":{"slot":0,"bytes":"4d0065006600670068ff030b"})",
			 R"(,"look":{"slot":3,"table":"AAAA"})", R"(,"look":{"slot":3,"bytes":"4d0065006600670068ff030b","name":"private"})"})
		check(!read(bad).look, bad);
}
