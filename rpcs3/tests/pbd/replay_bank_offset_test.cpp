#include "Emu/PBD/core/replay/pbd_replay_bank_offset.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/replay/pbd_replay_resource_reference.h"
#include "Emu/PBD/core/replay/pbd_replay_result_reference.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"

#include "pbd_test.h"

using namespace pbd::replay_bank_offset;
namespace rr = pbd::replay_resource;

namespace
{
	using pbd::test::check;

	// Invented banks have neighbouring slot bounds and catalogues of different element widths.
	constexpr std::uint32_t left_slot = 0x31000000, right_slot = left_slot + max_bank_span;
	constexpr std::uint32_t left_cursor_offset = 0x1840, right_cursor_offset = 0x1a24;
	constexpr rr::catalog left_samples{left_slot + 0x1828, 40, left_slot + 0x1878};
	constexpr rr::catalog left_records{left_slot + 0x16a0, 12, left_slot + 0x1a60};
	constexpr rr::catalog right_samples{right_slot + 0x1a00, 50, right_slot + 0x1a64};
	constexpr rr::catalog other_samples{right_slot + 0x1d00, 48, right_slot + 0x1d60};

	constexpr banks seen_from_left(std::uint16_t left_style, std::uint16_t right_style)
	{
		return {{right_slot, right_style, right_slot + max_bank_span}, {left_slot, left_style, left_slot + max_bank_span}};
	}
	constexpr banks seen_from_right(std::uint16_t left_style, std::uint16_t right_style)
	{
		return {{left_slot, left_style, left_slot + max_bank_span}, {right_slot, right_style, right_slot + max_bank_span}};
	}
	bool same(std::optional<reference> found, reference expected)
	{
		return found && found->base == expected.base && found->byte_offset == expected.byte_offset &&
		       found->bank_style == expected.bank_style;
	}
} // namespace

PBD_TEST(PbdReplayBankOffset, LeftoverCursorKeepsItsSlotOffsetWhenTheOpponentChanges)
{
	const auto cursor = left_slot + left_cursor_offset;
	const auto before = rr::identify(rr::section_kind::samples16, left_samples, 3, cursor);
	check(before && before->index == 12 && before->byte_offset == 0);
	const auto after = rr::identify(rr::section_kind::records80, left_records, 5, cursor);
	check(after && after->index == 5 && after->byte_offset == 16);
	const auto loaded = seen_from_right(5, 7);
	const auto offset = identify(cursor, loaded, cursor_alignment);
	check(same(offset, {base_kind::opposing, left_cursor_offset, 5}));
	check(resolve(*offset, loaded, cursor_alignment) == cursor);
	check(!resolve(*offset, seen_from_right(3, 7), cursor_alignment));
	auto moved = loaded;
	moved.opposing.base += 0x80;
	check(resolve(*offset, moved, cursor_alignment) == cursor + 0x80);
}

PBD_TEST(PbdReplayBankOffset, CursorIntoAReplacedImageIsCarriedAsAnOffset)
{
	const auto cursor = right_slot + right_cursor_offset;
	const auto before = rr::identify(rr::section_kind::samples16, right_samples, 3, cursor);
	check(before && before->index == 18 && before->byte_offset == 0);
	const auto offset = identify(cursor, seen_from_left(3, 2), cursor_alignment);
	check(same(offset, {base_kind::opposing, right_cursor_offset, 2}));
	check(resolve(*offset, seen_from_left(3, 2), cursor_alignment) == cursor);
	check(!resolve(*offset, seen_from_left(3, 3), cursor_alignment));
	check(!resolve(*offset, {{0, 0}, {left_slot, 3}}, cursor_alignment));
}

PBD_TEST(PbdReplayBankOffset, CursorAtTheEndOfTheSamplesIsAccepted)
{
	const auto end = other_samples.next;
	check(!rr::identify(rr::section_kind::samples16, other_samples, 7, end));
	const auto loaded = seen_from_left(5, 7);
	const auto offset = identify(end, loaded, cursor_alignment);
	check(same(offset, {base_kind::opposing, end - right_slot, 7}));
	check(resolve(*offset, loaded, cursor_alignment) == end);
}

PBD_TEST(PbdReplayBankOffset, CursorInTheExecutableTableIgnoresTheBanks)
{
	for (const auto cursor : {executable_table + 0x06, executable_table + 0x16, executable_table})
	{
		const auto offset = identify(cursor, seen_from_left(5, 7), cursor_alignment);
		check(same(offset, {base_kind::executable, cursor - executable_table, 0}));
		check(resolve(*offset, {}, cursor_alignment) == cursor);
	}
	check(!identify(executable_table + executable_table_bytes, {}, cursor_alignment));
	check(!valid({base_kind::executable, executable_table_bytes, 0}, cursor_alignment));
	check(!valid({base_kind::executable, 0xc, 7}, cursor_alignment));
}

PBD_TEST(PbdReplayBankOffset, OwnSlotIsTriedAfterTheOpposingSlot)
{
	const auto left = identify(left_slot + left_cursor_offset, seen_from_left(5, 7), cursor_alignment);
	check(same(left, {base_kind::own, left_cursor_offset, 5}));
	const auto right = identify(right_slot + 0x1d08, seen_from_right(5, 7), cursor_alignment);
	check(same(right, {base_kind::own, 0x1d08, 7}));
	check(span({left_slot, 5, left_slot + max_bank_span}, {right_slot, 7, right_slot + max_bank_span}) ==
		  right_slot - left_slot);
	check(span({right_slot, 7, right_slot + max_bank_span}, {left_slot, 5, left_slot + max_bank_span}) ==
		  max_bank_span);
}

PBD_TEST(PbdReplayBankOffset, LoadedImageEndExcludesTheMotionArchive)
{
	constexpr auto end = right_slot + 0x2246;
	constexpr auto archive = right_slot + 0x2250;
	const banks loaded{{right_slot, 6, end}, {left_slot, 5, left_slot + 0x3420}};
	check(identify(end - 2, loaded, cursor_alignment).has_value());
	check(!identify(end, loaded, cursor_alignment));
	check(!identify(end - 2, loaded, result_alignment));
	check(!identify(archive, loaded, cursor_alignment));
	check(!resolve({base_kind::opposing, archive - right_slot, 6}, loaded, result_alignment));
	check(!resolve({base_kind::opposing, 0, 6}, {{right_slot, 6}, loaded.own}, cursor_alignment));
	check(span({right_slot, 6, right_slot + max_bank_span + 2}, loaded.own) == 0);
}

PBD_TEST(PbdReplayBankOffset, WordOutsideEveryBaseIsRefused)
{
	const auto loaded = seen_from_left(3, 2);
	for (const std::uint32_t address : {0x19000000u, left_slot - 2, right_slot + max_bank_span, 0xfffffffeu, 0u})
		check(!identify(address, loaded, cursor_alignment));
	check(!identify(right_slot + right_cursor_offset + 1, loaded, cursor_alignment));
	check(!identify(right_slot + right_cursor_offset + 2, loaded, result_alignment));
	check(identify(right_slot + right_cursor_offset, loaded, result_alignment).has_value());
	check(valid({base_kind::own, max_bank_span - 2, 0}, cursor_alignment));
	check(!valid({base_kind::own, max_bank_span, 0}, cursor_alignment));
	check(!valid({base_kind::opposing, max_bank_span - 2, 0}, result_alignment));
	check(!valid({static_cast<base_kind>(7), 0, 0}, cursor_alignment));
	check(!valid({base_kind::opposing, 0, 0}, 8));
}

PBD_TEST(PbdReplayBankOffset, ResultBankOffsetRebuildsTheRetainedWord)
{
	namespace result = pbd::replay_result;
	const auto loaded = seen_from_right(5, 7);
	constexpr auto within_payload = 0x100u;
	constexpr auto address_offset = pbd::moveset_field::payload + within_payload;
	const auto offset = identify(left_slot + address_offset, loaded, result_alignment);
	check(same(offset, {base_kind::opposing, address_offset, 5}));
	const pbd::replay_carry::reaction_result_ref saved{result::result_kind::bank_offset, offset->byte_offset, offset->bank_style, offset->base};
	check(result::resolve_bank_offset(saved, loaded) == left_slot + address_offset);
	check(!result::resolve_bank_offset({result::result_kind::data_prefix, within_payload, 5}, loaded));
	check(!result::resolve_bank_offset({result::result_kind::bank_offset, address_offset + 2, 5, base_kind::opposing}, loaded));
	check(!result::resolve_prefix({result::result_kind::data_prefix, within_payload, 5, base_kind::own}, left_slot, left_records, 5));
}

PBD_TEST(PbdReplayBankOffset, AlternateImageLeavesTheFixedSlotAddressable)
{
	// A fixed resident slot is recognized only by the executable's named slot identity.
	constexpr auto fixed = stock_slots[0];
	constexpr auto cursor_offset = pbd::moveset_field::payload + 0x40;
	constexpr auto result_offset = pbd::moveset_field::payload + 0x80;
	constexpr auto cursor = fixed + cursor_offset, result = fixed + result_offset;
	constexpr auto end = fixed + pbd::moveset_field::payload + 0x200;
	banks loaded{{0x3a000000, 10, 0x3a004100}, {right_slot, 9, right_slot + 0x2210}};
	check(!identify(cursor, loaded, cursor_alignment));
	loaded.stock[0] = {fixed, 10, end};
	const reference expected{base_kind::stock_left, cursor_offset, 10};
	check(same(identify(cursor, loaded, cursor_alignment), expected));
	check(resolve(expected, loaded, cursor_alignment) == cursor);
	const pbd::replay_carry::reaction_result_ref saved{pbd::replay_carry::result_kind::bank_offset, result_offset, 10, base_kind::stock_left};
	check(pbd::replay_result::resolve_bank_offset(saved, loaded) == result);
	loaded.opposing = loaded.stock[0];
	check(resolve(expected, loaded, cursor_alignment) == cursor);
	check(same(identify(cursor, loaded, cursor_alignment), {base_kind::opposing, cursor_offset, 10}));
	loaded.stock[0].style = 12;
	check(!resolve(expected, loaded, cursor_alignment));
	loaded.stock[0] = {fixed + 0x10, 10, end};
	check(!resolve(expected, loaded, cursor_alignment));
	check(!valid({base_kind::stock_left, pbd::moveset_field::payload - 2, 10}, cursor_alignment));
}

PBD_TEST(PbdReplayBankOffset, AShorterStyleKeepsOnlyTheReactionWordAlreadyInTheActor)
{
	namespace carry = pbd::replay_carry;
	constexpr auto left = stock_slots[0], right = stock_slots[1];
	constexpr bank alternate{0x36204240, 12, 0x36206d28}, shorter{left, 12, left + 0x5200}, other{right, 7, right + 0x6100};
	constexpr auto cursor = left + 0x1087c, result = left + 0xc804;
	banks live{alternate, other, {shorter, other}};
	check(!identify(cursor, live, cursor_alignment));
	live.retained = cursor;
	const auto kept = identify(cursor, live, cursor_alignment);
	check(same(kept, {base_kind::stock_left, cursor - left, 12}), "The cursor left by the longer style was lost");
	check(!identify(cursor + 2, live, cursor_alignment));
	live.retained = result;
	const auto hit = identify(result, live, result_alignment);
	check(same(hit, {base_kind::stock_left, result - left, 12}), "The result left by the longer style was lost");

	carry::game_values saved;
	saved.reaction_cursor.emplace();
	saved.reaction_result.emplace();
	saved.reaction_cursor->ports[1] = {rr::section_kind::bank_offset, 0, kept->byte_offset, kept->bank_style, kept->base};
	saved.reaction_result->ports[1] = {carry::result_kind::bank_offset, hit->byte_offset, hit->bank_style, hit->base};
	const auto read = carry::decode_game_values(carry::encode_game_values(saved));
	check(read.value && read.value->reaction_cursor && read.value->reaction_result);
	const auto& port = read.value->reaction_cursor->ports[1];
	const reference ref{port.base, port.byte_offset, port.bank_style};
	banks fresh{shorter, other, {shorter, other}};
	check(!resolve(ref, fresh, cursor_alignment), "A file alone supplied an address beyond the loaded image");
	fresh.retained = cursor;
	check(resolve(ref, fresh, cursor_alignment) == cursor);
	check(!resolve({base_kind::opposing, cursor - left, 12}, fresh, cursor_alignment));
	check(!resolve({base_kind::stock_left, cursor - left, 7}, fresh, cursor_alignment));
	const auto& saved_result = read.value->reaction_result->ports[1];
	check(!pbd::replay_result::resolve_bank_offset(saved_result, fresh));
	fresh.retained = result;
	check(pbd::replay_result::resolve_bank_offset(saved_result, fresh) == result);
	fresh.retained = right + max_bank_span - 4;
	check(!identify(fresh.retained, fresh, result_alignment), "The last word cannot hold a whole record");
	fresh.retained = right + 0x8212;
	check(!identify(fresh.retained, fresh, result_alignment));
	check(same(identify(fresh.retained, fresh, cursor_alignment), {base_kind::stock_right, 0x8212, 7}));
}

PBD_TEST(PbdReplayBankOffset, AResultCanStraddleTheEndOfTheNewImage)
{
	constexpr auto left = stock_slots[0], result = left + 0x5200;
	constexpr bank shared{left, 12, result + 2};
	banks mirror{shared, shared, {shared, unused_right_slot(shared, shared)}};
	check(!retained_slot(mirror, result, cursor_alignment), "The last halfword still fits");
	check(!identify(result, mirror, result_alignment));
	check(retained_slot(mirror, result, result_alignment) == left, "The result extends two bytes past the image");
	mirror.retained = result;
	check(same(identify(result, mirror, result_alignment), {base_kind::stock_left, result - left, 12}));
	check(same(identify(result, mirror, cursor_alignment), {base_kind::opposing, result - left, 12}));
	check(!retained_slot(mirror, stock_slots[1] + max_bank_span, result_alignment));
}

PBD_TEST(PbdReplayBankOffset, AMirrorMatchKeepsAddressesFromThePairingBefore)
{
	namespace carry = pbd::replay_carry;
	constexpr auto left = stock_slots[0], right = stock_slots[1];
	constexpr bank shared{left, 12, left + 0x5200};
	constexpr auto cursor = right + 0x1c46, result = right + 0x2b18;
	banks live{shared, shared, {shared}};
	check(!identify(cursor, live, cursor_alignment), "Nothing describes the unused slot yet");
	live.stock[1] = unused_right_slot(live.own, live.opposing);
	const auto kept = identify(cursor, live, cursor_alignment);
	check(same(kept, {base_kind::stock_right, cursor - right, 12}), "The address kept from the pairing before was refused");
	check(same(identify(left + 0x1c46, live, cursor_alignment), {base_kind::opposing, 0x1c46, 12}),
		"An address in the shared image changed its form");

	carry::game_values saved;
	saved.reaction_cursor.emplace();
	saved.reaction_result.emplace();
	saved.reaction_cursor->ports[1] = {rr::section_kind::bank_offset, 0, kept->byte_offset, kept->bank_style, kept->base};
	const auto member = identify(result, live, result_alignment);
	check(same(member, {base_kind::stock_right, result - right, 12}), "The result kept from the pairing before was refused");
	saved.reaction_result->ports[0] = {carry::result_kind::bank_offset, member->byte_offset, member->bank_style, member->base};
	const auto read = carry::decode_game_values(carry::encode_game_values(saved));
	check(read.value && read.value->reaction_cursor && read.value->reaction_result, "The recorded start did not read back");

	// A freshly started game holds the same shared image and an empty right slot.
	banks fresh{shared, shared, {shared, unused_right_slot(shared, shared)}};
	const auto& port = read.value->reaction_cursor->ports[1];
	check(resolve({port.base, port.byte_offset, port.bank_style}, fresh, cursor_alignment) == cursor,
		"Playback restored another cursor");
	check(pbd::replay_result::resolve_bank_offset(read.value->reaction_result->ports[0], fresh) == result,
		"Playback restored another result");
	fresh.stock[1].style = 13;
	check(!resolve({port.base, port.byte_offset, port.bank_style}, fresh, cursor_alignment), "Another style's start resolved");
}

PBD_TEST(PbdReplayBankOffset, AMirrorMatchStillRefusesAnAddressOutsideTheUnusedSlot)
{
	constexpr auto left = stock_slots[0], right = stock_slots[1];
	constexpr bank shared{left, 12, left + 0x5200};
	const banks live{shared, shared, {shared, unused_right_slot(shared, shared)}};
	check(identify(right + pbd::moveset_field::payload, live, cursor_alignment).has_value(),
		"The unused slot was not described");
	for (const std::uint32_t address : {0x76bd9af8u, left + 0x5200, right + 0x20, right + max_bank_span, right + 0x1c47})
		check(!identify(address, live, cursor_alignment), "An address outside both slots was accepted");

	constexpr bank other{right, 9, right + 0x6100}, alternate{0x36204240, 12, 0x36204240 + 0x4100};
	check(!unused_right_slot(shared, other).base && !unused_right_slot(other, shared).base, "A filled right slot counted as unused");
	check(!unused_right_slot(shared, {left, 9, left + 0x5200}).base, "Two styles counted as a mirror match");
	check(!unused_right_slot(alternate, alternate).base && !unused_right_slot(shared, {}).base && !unused_right_slot({}, {}).base,
		"Two banks without the left slot counted as sharing it");
	check(!unused_right_slot({right, 12, right + 0x5200}, alternate).base, "A right slot in use counted as unused");
}

// The second game of a set: the style-copying fighter took its opponent's style, whose image is loaded once, in the left slot.
PBD_TEST(PbdReplayBankOffset, ACopiedStyleKeepsAddressesFromThePairingBefore)
{
	constexpr auto left = stock_slots[0], right = stock_slots[1];
	constexpr bank shared{left, 30, left + 0x12000}, alternate{0x40748340, 30, 0x40748340 + 0x4100};
	const auto unused = unused_right_slot(alternate, shared);
	const banks copier{shared, alternate, {shared, unused}}, opponent{alternate, shared, {shared, unused}};
	check(same(identify(right + 0x10c1c, copier, cursor_alignment), {base_kind::stock_right, 0x10c1c, 30}));
	check(same(identify(right + 0x10b6c, opponent, cursor_alignment), {base_kind::stock_right, 0x10b6c, 30}));
	check(resolve({base_kind::stock_right, 0x10c1c, 30}, copier, cursor_alignment) == 0x216c8d9c, "Playback restored another cursor");
}

PBD_TEST(PbdReplayBankOffset, EachBaseReadsBackByItsName)
{
	for (const auto base : {base_kind::opposing, base_kind::own, base_kind::stock_left, base_kind::stock_right,
			 base_kind::executable})
		check(parse_base(name(base)) == base);
	check(!parse_base("address"));
	check(!parse_base(""));
}
