#include "pbd_test.h"
#include "custom_catalogue_fixture.h"

#include "Emu/PBD/core/customs/pbd_custom_look.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"

#include <array>
#include <string>

using pbd::test::check;

namespace
{
	using namespace pbd::custom_look;

	using pbd::test::first_fixture_row;
	using pbd::test::second_fixture_row;

	std::array<u8, blocks_size> saved_blocks()
	{
		std::array<u8, blocks_size> out{};
		for (u32 i = 0; i < blocks_size; ++i)
			out[i] = static_cast<u8>(i * 7 + 3);
		return out;
	}

	u16 item_at(const std::array<u8, blocks_size>& blocks, u32 costume, u32 slot)
	{
		const u32 at = costume * block_size + equipped_offset + slot * 2;
		return static_cast<u16>(blocks[at] << 8 | blocks[at + 1]);
	}
} // namespace

PBD_TEST(PbdCustomLook, TheBlocksAreWhereTheGameKeepsThem)
{
	check(record_address(0) == 0x106c9934 && record_address(1) == 0x106c9b28);
	// The save's blocks: save_blocks_offset into the loaded save, one blocks_size run per fighter.
	check(save_blocks_address(0) == 0x10685180 && save_blocks_address(31) == 0x10685180 + 31 * 0x108);
	check(blocks_size == 0x108 && equipped_offset + item_slots * 2 <= colour_offset && colour_offset + colour_parts < block_size);
	// The three blocks end before the PLAYER DATA numbers the records also hold.
	check(blocks_size <= pbd::game_profile::wins_offset);
}

PBD_TEST(PbdCustomLook, ItemsGoToTheirPartsSlot)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto* row = catalogue_row(first_fixture_row);
	check(row && part_of(*row, 101) == 0u && part_of(*row, 102) == 1u && part_of(*row, 103) == 2u && part_of(*row, 104) == 3u);
	check(!part_of(*row, 105) && !part_of(*row, 1) && !part_of(*row, 127) && !part_of(*row, 200));
	// In any slot order, each item lands in its part's slot.
	const auto normal = normalise({first_fixture_row, {104, 101, 103, 102}, {own_colour, 3, 8}});
	check(normal && normal->items == std::array<u16, 4>{101, 102, 103, 104} && normal->colours == std::array<s8, 3>{own_colour, 3, 8});
	// The loader's other spellings of none become 0xffff.
	const auto sparse = normalise({first_fixture_row, {0, 0x8000, 110, 0xfffe}, {own_colour, own_colour, own_colour}});
	check(sparse && sparse->items == std::array<u16, 4>{no_item, no_item, no_item, 110});
}

PBD_TEST(PbdCustomLook, LooksTheGameCouldNotShowAreRefused)
{
	const pbd::test::custom_catalogue_scope fixture;
	// An item of another costume, two items for one part, a colour past its list.
	check(!normalise({first_fixture_row, {105, no_item, no_item, no_item}}));
	check(normalise({second_fixture_row, {105, no_item, no_item, no_item}}));
	check(!normalise({first_fixture_row, {101, 111, no_item, no_item}}));
	check(!normalise({first_fixture_row, {no_item, no_item, no_item, no_item}, {7, own_colour, own_colour}}));
	check(!normalise({first_fixture_row, {no_item, no_item, no_item, no_item}, {-2, own_colour, own_colour}}));
	// Items or colours on a costume the game never dresses, or a row outside the table.
	check(!normalise({4, {no_item, no_item, no_item, no_item}, {0, own_colour, own_colour}}));
	check(!normalise({19, {3, no_item, no_item, no_item}}));
	check(!normalise({86, {}}));
	// The defaults are a look on every row of the table, dressed or not.
	check(normalise(look{4}) == look{4} && !normalise(look{84}) && !normalise(look{85}));
	// What a player shows: the look, or the row's defaults.
	check(shown({first_fixture_row, {101, 111, no_item, no_item}}) == look{first_fixture_row});
	check(shown({first_fixture_row, {101, no_item, no_item, no_item}}).items[0] == 101);
}

PBD_TEST(PbdCustomLook, TheRecordKeepsTheSavedBlocksWithTheLookOnItsCostume)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto saved = saved_blocks();
	const auto dressed = record_blocks(saved, shown({second_fixture_row, {106, 107, 108, 109}, {0, own_colour, 5}}));
	for (u32 costume = 0; costume < block_count; ++costume)
	{
		// Owned items and owned-colour masks stay as saved, and so does the byte after the colours.
		for (u32 i = 0; i < equipped_offset; ++i)
			check(dressed[costume * block_size + i] == saved[costume * block_size + i]);
		for (u32 i = equipped_offset + item_slots * 2; i < colour_offset; ++i)
			check(dressed[costume * block_size + i] == saved[costume * block_size + i]);
		check(dressed[costume * block_size + block_size - 1] == saved[costume * block_size + block_size - 1]);
	}
	// The chosen costume (row 78 is costume 1) wears the look; the others their defaults.
	check(item_at(dressed, 1, 0) == 106 && item_at(dressed, 1, 1) == 107 && item_at(dressed, 1, 2) == 108 && item_at(dressed, 1, 3) == 109);
	check(dressed[block_size + colour_offset] == 0 && dressed[block_size + colour_offset + 1] == 0xff && dressed[block_size + colour_offset + 2] == 5);
	for (const u32 costume : {0u, 2u})
	{
		for (u32 slot = 0; slot < item_slots; ++slot)
			check(item_at(dressed, costume, slot) == no_item);
		for (u32 part = 0; part < colour_parts; ++part)
			check(dressed[costume * block_size + colour_offset + part] == 0xff);
	}
	// A default look clears every costume; a row the game never dresses touches only the equipped items and colours.
	const auto plain = record_blocks(saved, look{first_fixture_row});
	for (u32 costume = 0; costume < block_count; ++costume)
		check(item_at(plain, costume, 0) == no_item && plain[costume * block_size + colour_offset] == 0xff);
	check(record_blocks(saved, look{81}) == record_blocks(saved, look{first_fixture_row}));
	check(record_blocks(saved, {first_fixture_row, {101, 111, no_item, no_item}}) == plain);
}

PBD_TEST(PbdCustomLook, ShopInventoryContainsOnlyTheFightersOwnCatalogue)
{
	const pbd::test::custom_catalogue_scope fixture;
	u32 edited = 0;
	for (u32 selected = 0; selected < 84; ++selected)
	{
		const auto& row = pbd::test::custom_catalogue_fixture[selected];
		const auto blocks = shop_blocks(look{selected});
		check(blocks.has_value() == row.dressable);
		if (!blocks)
			continue;
		++edited;
		check(read_record(*blocks, selected) == look{selected});
		for (const auto& costume : pbd::test::custom_catalogue_fixture)
		{
			if (costume.fighter != row.fighter || !costume.dressable)
				continue;
			const auto* block = blocks->data() + costume.costume * block_size;
			std::array<bool, 128> seen{};
			for (u32 slot = 0; slot < 32; ++slot)
			{
				const u16 item = static_cast<u16>(u16{block[slot * 2]} << 8 | block[slot * 2 + 1]);
				if (!item)
					continue;
				check(part_of(costume, item) && !seen[item]);
				seen[item] = true;
			}
			for (u16 item = 1; item < 128; ++item)
				check(seen[item] == part_of(costume, item).has_value());
			for (u32 part = 0; part < colour_parts; ++part)
			{
				u32 mask = 0;
				for (u32 byte = 0; byte < 4; ++byte)
					mask = mask << 8 | block[0x48 + part * 4 + byte];
				check(mask == (u32{1} << costume.colours[part]) - 1);
			}
		}
	}
	check(edited == 3 && !shop_blocks(look{84}) && !shop_blocks(look{85}));
}

PBD_TEST(PbdCustomLook, ShopReadbackValidatesEquippedItemsAndColours)
{
	const pbd::test::custom_catalogue_scope fixture;
	const look wanted{second_fixture_row, {106, 107, 108, 109}, {0, own_colour, 8}};
	auto blocks = shop_blocks(wanted);
	check(blocks && read_record(*blocks, second_fixture_row) == wanted);
	check(!read_record(*blocks, 19) && !read_record(*blocks, 84) && !read_record(*blocks, 86));
	check(!part_of(*catalogue_row(second_fixture_row), 127));
	(*blocks)[block_size + equipped_offset + 1] = 127;
	check(!read_record(*blocks, second_fixture_row));
	blocks = shop_blocks(wanted);
	(*blocks)[block_size + colour_offset] = 7;
	check(!read_record(*blocks, second_fixture_row));
	check(!shop_blocks({first_fixture_row, {101, 111, no_item, no_item}}));
}

PBD_TEST(PbdCustomLook, ARolledAuraColourStaysOnTheFightersAura)
{
	const pbd::test::custom_catalogue_scope fixture;
	const auto raw = static_cast<u16>(pbd::test::fixture_aura);
	const auto coloured = static_cast<u16>(0x0d00 | raw);
	const auto* dressed = catalogue_row(first_fixture_row);
	check(dressed && part_of(*dressed, raw) == 3u && part_of(*dressed, coloured) == 3u);
	check(part_of(*dressed, static_cast<u16>(0x1b00 | raw)) == 3u);
	check(!part_of(*dressed, static_cast<u16>(0x1c00 | raw)));
	check(!part_of(*dressed, 0x0d6e) && !part_of(*dressed, 0x0d65));
	const auto* other = catalogue_row(0);
	check(other && part_of(*other, raw) == 0u && !part_of(*other, coloured));
	const look aura{first_fixture_row, {no_item, no_item, no_item, coloured}};
	check(normalise({first_fixture_row, {coloured, no_item, no_item, no_item}}) == aura && shown(aura) == aura);
	const auto worn = record_blocks(saved_blocks(), aura);
	check(item_at(worn, 0, 3) == coloured && read_record(worn, first_fixture_row) == aura);
	const auto shop = shop_blocks(aura);
	check(shop && item_at(*shop, 0, 3) == coloured && read_record(*shop, first_fixture_row) == aura);
	check(pbd::custom_wire::unpack(pbd::custom_wire::pack(aura)) == aura);
}

PBD_TEST(PbdCustomLook, PracticeStartCarriesAnOptionalLook)
{
	using pbd::practice::start::parse;
	const std::string head = R"({"schema":"pbd-practice-start-1","id":"one","characterId":"lili","characterRow":77,"costume":0,"stage":23)";
	const auto none = parse(head + "}");
	check(none.value && !none.value->custom);
	const auto with = parse(head + R"(,"custom":{"items":[101,102,103,65535],"colours":[255,3,11]}})");
	check(with.value && with.value->custom);
	check(with.value->custom->items == std::array<u16, 4>{101, 102, 103, no_item});
	check(with.value->custom->colours == std::array<s8, 3>{own_colour, 3, 11});
	const auto oversize = parse(head + R"(,"custom":")" + std::string(20000, 'x') + "\"}");
	check(oversize.value && oversize.value->custom == look{77});
	// The look's shape is checked: four items, three colours, nothing else, each in range.
	for (const char* custom : {R"({"items":[101,102,103],"colours":[255,3,11]})", R"({"items":[101,102,103,1,2],"colours":[255,3,11]})",
			 R"({"items":[101,102,103,65536],"colours":[255,3,11]})", R"({"items":[101,102,103,1],"colours":[256,3,11]})",
			 R"({"items":[101,102,103,1],"colours":[255,3]})", R"({"items":[101,102,103,1],"colours":[255,3,11],"name":"x"})",
			 R"([101,102,103,1])", R"({"items":[101,102,103,-1],"colours":[255,3,11]})"})
	{
		const auto invalid = parse(head + R"(,"custom":)" + custom + "}");
		check(invalid.value && invalid.value->custom && *invalid.value->custom == look{77}, custom);
		check(!parse(head + R"(,"portrait":true,"custom":)" + custom + "}").value);
	}
}

PBD_TEST(PbdCustomLook, OpeningWritesAfterTheOutgoingSelectorAndBeforeModelLoading)
{
	using pbd::practice::start::look_boundary;
	check(!look_boundary(false, false, 10, 2, 44));
	check(!look_boundary(true, false, 10, 3, 44));
	check(!look_boundary(true, false, 10, 3, 2));
	check(look_boundary(true, false, 10, 2, 44));
	check(!look_boundary(true, true, 10, 2, 44));
	check(!look_boundary(true, false, 4, 2, 44));
	check(!look_boundary(true, false, 10, 2, 2));
	for (const u32 scene : {7u, 8u, 9u, 10u, 17u})
		check(!look_boundary(true, false, 10, scene, 44));
}
