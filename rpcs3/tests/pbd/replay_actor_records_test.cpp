#include "Emu/PBD/core/replay/pbd_replay_actor_records.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"

#include "pbd_test.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string_view>
#include <utility>

namespace
{
	namespace carry = pbd::replay_carry;
	namespace mem = pbd::replay_memory;
	namespace actor_field = pbd::actor_field;
	namespace moveset_field = pbd::moveset_field;
	using carry::records_refusal;
	using pbd::test::check;

	namespace banks = pbd::replay_bank_offset;
	constexpr std::uint32_t bases[] = {0x30213140, 0x31215160}, models[] = {0x48211340, 0x48213760};
	constexpr std::uint32_t boot_roots[] = {0x38211140, 0x38213740};
	constexpr std::uint32_t alien = 0x76bd9af8;
	constexpr std::uint32_t archive = 0x35000000;
	constexpr std::uint32_t alt = 0x36204240;
	constexpr auto fixed_left = banks::stock_slots[0], fixed_right = banks::stock_slots[1];

	// Six invented clip pairs, with an independent map of the loader's six destination slots.
	struct pick
	{
		std::uint32_t style, fighter, row, end;
		carry::clip_pair_words pairs, slots;
	};
	constexpr pick make_pick(std::uint32_t side, std::uint32_t style, std::uint32_t fighter,
		std::uint32_t row, std::uint32_t length)
	{
		const auto base = bases[side];
		const auto end = base + length;
		carry::clip_pair_words pairs{
			base + 0x340, archive + 0x100 * row,
			base + 0x9b0, archive + 0x100 * row + 8,
			base + 0xd18, archive + 0x100 * row + 16,
			end - 0x28, archive + 0x100 * row + 24,
			end - 0x18, archive + 0x100 * row + 32,
			end - 8, archive + 0x100 * row + 40};
		return {style, fighter, row, end, pairs,
			{pairs[4], pairs[5], pairs[2], pairs[3], pairs[2], pairs[3],
				pairs[6], pairs[7], pairs[8], pairs[9], pairs[10], pairs[11]}};
	}
	constexpr pick left_first = make_pick(0, 3, 4, 19, 0x9a00);
	constexpr pick right_first = make_pick(1, 5, 6, 31, 0x9e00);
	constexpr pick left_second = make_pick(0, 7, 8, 37, 0xad00);
	constexpr pick right_second = make_pick(1, 9, 10, 53, 0xc600);
	constexpr std::array<std::uint32_t, 12> slot_words = {
		0x828, 0x82c, 0x83c, 0x840, 0x850, 0x854, 0x864, 0x868, 0x878, 0x87c, 0x88c, 0x890};

	struct played
	{
		std::array<std::uint32_t, 6> moves;
		std::uint32_t cursor, result, bone_root;
	};
	constexpr std::array<std::uint32_t, 6> move_words = {0xc0, 0xc4, 0x320, 0x7e4, 0x818, 0x81c};
	constexpr auto simple_move = bases[0] + 0x108;
	constexpr auto left_move = simple_move + 0x1000;
	constexpr auto right_move = bases[1] + 0x11c4;
	constexpr auto stale_move = bases[1] + 0x144c;
	constexpr auto on_opponent = bases[1] + 0x1a88;
	constexpr auto right_cursor = bases[1] + 0x630e;
	constexpr auto executable_cursor = banks::executable_table + banks::executable_table_bytes - 4;
	constexpr played game2_left{{left_move, left_move, 0, left_move, bases[0] + 0x1718, bases[0] + 0x2564},
		right_cursor, bases[1] + 0x788, 0x38677100};
	constexpr played game2_right{{right_move, right_move, 0, right_move, bases[1] + 0x1558, bases[1] + 0x1394},
		bases[1] + 0x671a, bases[0] + 0x698, 0x38679100};
	constexpr played game3_left{{bases[0] + 0x248c, bases[0] + 0x248c, 0, on_opponent, bases[0] + 0x264c, bases[0] + 0x26e8},
		executable_cursor, bases[1] + 0x3088, 0x3867a100};
	constexpr played game3_right{{right_move, right_move, 0, right_move, stale_move, bases[1] + 0x137c},
		executable_cursor, bases[0] + 0x3198, 0x3867b100};

	std::uint32_t actor(std::uint32_t side)
	{
		return mem::actors + mem::actor_stride * side;
	}
	void put(carry::actor_records& records, std::uint32_t side, std::uint32_t offset, std::uint32_t value,
		std::uint32_t size = 4)
	{
		for (std::uint32_t at = 0; at < size; ++at)
			records.bytes[mem::actor_stride * side + offset + at] = static_cast<std::uint8_t>(value >> 8 * (size - 1 - at));
	}
	// The words a fresh boot and a recording both hold for a pick: side and port, placement, pick, COM-bank words, clip
	// slots.
	void place(carry::actor_records& records, std::uint32_t side, const pick& chosen)
	{
		put(records, side, actor_field::side, side, 2);
		put(records, side, actor_field::port, side, 2);
		put(records, side, actor_field::style, chosen.style, 2);
		put(records, side, actor_field::fighter, chosen.fighter, 2);
		put(records, side, actor_field::row, chosen.row, 2);
		put(records, side, actor_field::moveset, bases[side]);
		put(records, side, actor_field::model, models[side]);
		put(records, side, actor_field::moveset_slots[0], bases[side]);
		put(records, side, actor_field::move_moveset, bases[side]);
		for (std::size_t word = 0; word < slot_words.size(); ++word)
			put(records, side, slot_words[word], chosen.slots[word]);
	}
	struct boot
	{
		carry::actor_records held;
		std::array<carry::loaded_side, 2> loaded;
	};
	// A fresh boot at the match initializer of a game with these picks: its actors over zeros with the bone-root objects
	// it made, and the images and bone roots it loaded.
	boot fresh(const pick& left, const pick& right)
	{
		const pick* picks[] = {&left, &right};
		boot out;
		for (std::uint32_t side = 0; side < 2; ++side)
		{
			place(out.held, side, *picks[side]);
			put(out.held, side, actor_field::bone_root, boot_roots[side]);
			out.loaded[side] = {picks[side]->end, picks[side]->pairs, actor(side)};
		}
		return out;
	}
	// The same game as a played set left it at that initializer, with 0x5a in every scalar byte: links to the other
	// actor, both contact owners the actor itself, the first contact selected, its own side flag, the given moves, a full
	// list of hits, two bone segments, and contacts on the first and the last sphere.
	carry::actor_records recorded(const pick& left, const pick& right, const played& left_words, const played& right_words)
	{
		const pick* picks[] = {&left, &right};
		const played* words[] = {&left_words, &right_words};
		carry::actor_records out;
		out.bytes.fill(0x5a);
		for (std::uint32_t side = 0; side < 2; ++side)
		{
			place(out, side, *picks[side]);
			put(out, side, actor_field::moveset_slots[1], bases[side]);
			for (const std::uint32_t link : {0x5cu, 0x60u, 0x64u})
				put(out, side, link, actor(1 - side));
			put(out, side, 0x530, actor(side));
			put(out, side, 0x580, actor(side));
			put(out, side, 0x5d0, actor(side) + 0x530);
			put(out, side, 0x17c, 7, 2);
			put(out, side, 0x197, 2, 1);
			put(out, side, 0x568, 0, 2);
			put(out, side, 0x5b8, 13, 2);
			put(out, side, 0x8a0, mem::side_flags + 4 * side);
			for (std::size_t move = 0; move < move_words.size(); ++move)
				put(out, side, move_words[move], words[side]->moves[move]);
			put(out, side, 0x2bc, words[side]->cursor);
			for (const std::uint32_t unset : {0x300u, 0x8a8u, 0x8acu})
				put(out, side, unset, 0);
			put(out, side, 0x324, words[side]->result);
			put(out, side, actor_field::bone_root, words[side]->bone_root);
		}
		return out;
	}
	carry::actor_records game2()
	{
		return recorded(left_first, right_first, game2_left, game2_right);
	}
	struct word_case
	{
		std::uint32_t side, offset, value;
	};
	// The plan of game 2's recording over its fresh boot, with one word changed.
	carry::records_write with_word(word_case changed)
	{
		auto saved = game2();
		put(saved, changed.side, changed.offset, changed.value);
		const auto boot = fresh(left_first, right_first);
		return carry::plan_actor_records(saved, boot.held, boot.loaded);
	}
	bool refused(const carry::records_write& write, records_refusal refusal, word_case at)
	{
		return write.refusal == refusal && write.side == at.side && write.offset == at.offset && write.value == at.value;
	}
	std::uint32_t differing(const carry::actor_records& a, const carry::actor_records& b)
	{
		std::uint32_t count = 0;
		for (std::size_t at = 0; at < a.bytes.size(); ++at)
			if (a.bytes[at] != b.bytes[at])
				++count;
		return count;
	}
	bool bone_root_byte(std::size_t at)
	{
		const auto offset = at % mem::actor_stride;
		return offset >= actor_field::bone_root && offset < actor_field::bone_root + 4;
	}
} // namespace

PBD_TEST(PbdReplayActorRecords, ReadsEachSidesPlacementAsBigEndianWords)
{
	const auto records = fresh(left_first, right_first).held;
	const auto left = carry::placement_of(records, 0), right = carry::placement_of(records, 1);
	check(left.bank == bases[0] && left.style == 3 && left.model == models[0] && left.fighter == 4 && left.row == 19,
		"Left placement misread");
	check(right.bank == bases[1] && right.style == 5 && right.model == models[1] && right.fighter == 6 && right.row == 31,
		"Right placement misread");
}

PBD_TEST(PbdReplayActorRecords, AnImageEndsEightBytesPastItsHighestClip)
{
	for (const auto* chosen : {&left_first, &right_first, &left_second, &right_second})
		check(carry::image_end(chosen->pairs) == chosen->end, "Image end misread");
}

PBD_TEST(PbdReplayActorRecords, WritesAPlayedGameOverItsFreshBootButKeepsEachBoneRoot)
{
	// The recording's game 1 left links, moves and another bone-root pool order than the replay's fresh boot holds.
	const auto saved = game2();
	const auto boot = fresh(left_first, right_first);
	const auto write = carry::plan_actor_records(saved, boot.held, boot.loaded);
	check(write.refusal == records_refusal::none, "A played game 2 refused");
	bool taken_right = true;
	for (std::size_t at = 0; at < write.image.bytes.size(); ++at)
		taken_right = taken_right && write.image.bytes[at] == (bone_root_byte(at) ? boot.held : saved).bytes[at];
	check(taken_right, "Byte taken from the wrong side");
	check(carry::records_word(write.image, 0, actor_field::bone_root) == boot_roots[0] &&
			  carry::records_word(write.image, 1, actor_field::bone_root) == boot_roots[1],
		"A recorded bone-root address was written");
	check(write.changed == differing(write.image, boot.held), "Changed bytes miscounted");
}

PBD_TEST(PbdReplayActorRecords, IdenticalActorsChangeNothing)
{
	const auto boot = fresh(left_first, right_first);
	const auto write = carry::plan_actor_records(boot.held, boot.held, boot.loaded);
	check(write.refusal == records_refusal::none && write.image == boot.held && write.changed == 0, "Identical actors changed");
	auto bone_root_only = boot.held;
	put(bone_root_only, 1, actor_field::bone_root, game2_right.bone_root);
	const auto kept = carry::plan_actor_records(bone_root_only, boot.held, boot.loaded);
	check(kept.refusal == records_refusal::none && kept.image == boot.held && kept.changed == 0,
		"A recorded bone-root address was written");
	const auto saved = game2();
	const auto same = carry::plan_actor_records(saved, saved, boot.loaded);
	check(same.refusal == records_refusal::none && same.changed == 0, "A played game changed over itself");
	auto one_move = boot.held;
	put(one_move, 0, 0xc0, left_move);
	const auto moved = carry::plan_actor_records(one_move, boot.held, boot.loaded);
	check(moved.refusal == records_refusal::none && moved.changed == 4, "One move record miscounted");
}

PBD_TEST(PbdReplayActorRecords, CarriesStaleMoveRecordsAfterACharacterChange)
{
	// The right side changed picks; its prior move names a whole record inside the new image, not a catalog boundary.
	const auto stale = fresh(left_first, right_second);
	const auto write = carry::plan_actor_records(recorded(left_first, right_second, game2_left, game3_right), stale.held, stale.loaded);
	check(write.refusal == records_refusal::none && carry::records_word(write.image, 1, 0x818) == stale_move,
		"A stale move record refused or changed");
	// The whole of game 3, whose left move record names a record in the right side's image.
	const auto third = fresh(left_second, right_second);
	check(carry::plan_actor_records(recorded(left_second, right_second, game3_left, game3_right), third.held, third.loaded).refusal ==
			  records_refusal::none,
		"Game 3 refused");
}

PBD_TEST(PbdReplayActorRecords, AcceptsEveryValueAWordMayHold)
{
	const word_case cases[] = {
		{0, 0xc0, on_opponent},                                // a move record in the opposing image
		{0, 0xc0, left_first.end - mem::com_record_span},      // the last whole record before the image's end
		{0, 0x2bc, executable_cursor},                         // the cursor in the executable table
		{1, 0x2bc, right_first.end - banks::cursor_alignment}, // the cursor on the image's last halfword
		{0, 0xbc, bases[1]},                                   // the current bank switched to the opponent's
		{0, 0x58, 0},                                          // a bank word a fresh actor holds
		{0, 0x5d0, actor(0) + 0x580},                          // the second contact selected
		{0, 0x300, bases[0] + 0x2400},                         // a reaction entry in the own image
		{0, 0x878, left_first.slots[8]},                       // slot 4's own default
	};
	for (const auto& accepted : cases)
		check(with_word(accepted).refusal == records_refusal::none, "An allowed value refused");
	auto boot = fresh(left_first, right_first);
	boot.loaded[1].image_end = bases[1] + banks::max_bank_span;
	check(carry::plan_actor_records(game2(), boot.held, boot.loaded).refusal == records_refusal::none,
		"An image ending at the slot's end refused");
}

PBD_TEST(PbdReplayActorRecords, RefusesAnIndexPastTheTableItNames)
{
	const auto boot = fresh(left_first, right_first);
	const auto plan = [&](std::uint32_t side, std::uint32_t offset, std::uint32_t value, std::uint32_t size)
	{
		auto saved = game2();
		put(saved, side, offset, value, size);
		return carry::plan_actor_records(saved, boot.held, boot.loaded);
	};
	struct index_case
	{
		std::uint32_t offset, size, last;
	};
	// The controller port, the listed hits, the bone segments in use and the sphere of each hit contact.
	const index_case cases[] = {{0x3c, 2, 1}, {0x17c, 2, 7}, {0x197, 1, 4}, {0x568, 2, 13}, {0x5b8, 2, 13}};
	for (const auto& at : cases)
		for (std::uint32_t side = 0; side < 2; ++side)
		{
			check(plan(side, at.offset, at.last, at.size).refusal == records_refusal::none, "The last entry of a table refused");
			for (const auto value : {at.last + 1, at.size == 1 ? 0xffu : 0xffffu})
				check(refused(plan(side, at.offset, value, at.size), records_refusal::index, {side, at.offset, value}),
					"An index past its table accepted");
		}
	// A fighter's record names its own side.
	check(refused(plan(0, 0x12, 1, 2), records_refusal::index, {0, 0x12, 1}) &&
			  refused(plan(1, 0x12, 0, 2), records_refusal::index, {1, 0x12, 0}),
		"The other side's number accepted");
}

PBD_TEST(PbdReplayActorRecords, RefusesAClipSlotThatIsNotTheLoadedPair)
{
	const word_case cases[] = {
		{0, 0x878, alien},                // unmapped
		{0, 0x878, left_first.slots[6]},  // another clip of the same image
		{0, 0x878, right_first.slots[8]}, // the other side's default
		{0, 0x87c, 0},
	};
	for (const auto& clip : cases)
		check(refused(with_word(clip), records_refusal::clip, clip), "A foreign clip word accepted");
	// Every slot word moved by 8, on each side, is refused at its own offset.
	for (std::uint32_t side = 0; side < 2; ++side)
		for (std::size_t word = 0; word < slot_words.size(); ++word)
		{
			const word_case moved{side, slot_words[word], (side ? right_first : left_first).slots[word] + 8};
			check(refused(with_word(moved), records_refusal::clip, moved), "A moved slot word accepted");
		}
}

PBD_TEST(PbdReplayActorRecords, RefusesThePreviousStylesClipPair)
{
	// The left side changed picks but slot 4 still holds the previous pair.
	const auto boot = fresh(left_second, right_first);
	auto saved = recorded(left_second, right_first, game3_left, game2_right);
	check(carry::plan_actor_records(saved, boot.held, boot.loaded).refusal == records_refusal::none, "Game 3 refused");
	put(saved, 0, 0x878, left_first.slots[8]);
	put(saved, 0, 0x87c, left_first.slots[9]);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::clip, {0, 0x878, left_first.slots[8]}),
		"A previous style's clip pair accepted");
}

PBD_TEST(PbdReplayActorRecords, RefusesHistoryThatLeavesNoWholeRecordInEitherImage)
{
	const word_case cases[] = {
		{0, 0xc0, left_first.end + 0x100},                                   // past the own image's end
		{0, 0xc0, archive},                                                  // the motion archive
		{0, 0xc0, left_move + 2},                                            // off a word
		{0, 0x818, bases[0] + 0x180},                                        // the image header
		{0, 0xc0, left_first.end - mem::com_record_span + 4},                // a record that would run past the end
		{0, 0x2bc, banks::executable_table + banks::executable_table_bytes}, // just past the executable table
		{0, 0x2bc, banks::executable_table - banks::cursor_alignment},       // just before the executable table
		{0, 0x2bc, executable_cursor + 1},                                   // off a halfword in the executable table
		{0, 0x2bc, right_cursor + 1},                                        // off a halfword in an image
		{1, 0x2bc, right_first.end},                                         // just past the image's end
		{1, 0x324, alien},
		{0, 0x320, right_first.end + 0x200}, // past the opposing image's end
		{0, 0x300, left_first.end + 0x400},  // between the two images
	};
	for (const auto& history : cases)
		check(refused(with_word(history), records_refusal::history, history),
			"A history pointer misaligned or without a whole record in either image accepted");
}

PBD_TEST(PbdReplayActorRecords, RefusesBankWordsLinksAndExtensionsThatNameAnythingElse)
{
	const std::pair<word_case, records_refusal> cases[] = {
		{{0, 0x54, bases[0] + 4}, records_refusal::bank_word},
		{{0, 0x5c, actor(0)}, records_refusal::link},
		{{1, 0x64, alien}, records_refusal::link},
		{{0, 0x530, actor(1)}, records_refusal::link},
		{{0, 0x5d0, actor(1) + 0x530}, records_refusal::link},
		{{0, 0x8a0, mem::side_flags + 4}, records_refusal::link},
		{{1, 0x8a8, alien}, records_refusal::extension},
	};
	for (const auto& [word, refusal] : cases)
		check(refused(with_word(word), refusal, word), "A foreign word accepted");
}

PBD_TEST(PbdReplayActorRecords, RefusesEveryPointerWordThatLeavesItsRule)
{
	// Each pointer word of the field table holds an unmapped address, on either side. The offsets are spelled out
	// rather than taken from replay_memory's lists, so a word dropped from one of those lists still fails here.
	using enum records_refusal;
	const std::pair<std::uint32_t, records_refusal> words[] = {{0x54, bank_word}, {0x58, bank_word}, {0xbc, bank_word},
		{0x5c, link}, {0x60, link}, {0x64, link}, {0x530, link}, {0x580, link}, {0x5d0, link}, {0x8a0, link},
		{0xc0, history}, {0xc4, history}, {0x320, history}, {0x7e4, history}, {0x818, history}, {0x81c, history},
		{0x300, history}, {0x324, history}, {0x2bc, history}, {0x8a8, extension}, {0x8ac, extension}};
	for (std::uint32_t side = 0; side < 2; ++side)
		for (const auto& [offset, refusal] : words)
		{
			const word_case bad{side, offset, alien};
			check(refused(with_word(bad), refusal, bad), "A pointer word outside its rule accepted");
		}
}

PBD_TEST(PbdReplayActorRecords, RefusesAnImageOrBoneRootThatDoesNotFitItsSide)
{
	const auto saved = game2();
	const auto plan_with = [&](std::uint32_t side, carry::loaded_side loaded)
	{
		auto boot = fresh(left_first, right_first);
		boot.loaded[side] = loaded;
		return carry::plan_actor_records(saved, boot.held, boot.loaded);
	};
	check(refused(plan_with(1, {right_first.end, right_first.pairs, 0}), records_refusal::bone_root, {1, actor_field::bone_root, 0}),
		"A dangling bone root accepted");
	check(refused(plan_with(0, {bases[0] + moveset_field::payload - 4, left_first.pairs, actor(0)}), records_refusal::image,
			  {0, actor_field::moveset, bases[0] + moveset_field::payload - 4}),
		"An image ending in its header accepted");
	check(refused(plan_with(1, {bases[1] + banks::max_bank_span + 4, right_first.pairs, actor(1)}), records_refusal::image,
			  {1, actor_field::moveset, bases[1] + banks::max_bank_span + 4}),
		"An image ending past its slot accepted");
	check(refused(plan_with(0, {0, {}, actor(0)}), records_refusal::image, {0, actor_field::moveset, 0}),
		"An image without its header accepted");
}

PBD_TEST(PbdReplayActorRecords, RefusesAnotherPlacementOrPickAndNamesTheSide)
{
	const std::pair<word_case, records_refusal> words[] = {
		{{1, actor_field::moveset, bases[0]}, records_refusal::bank_moved},
		{{1, actor_field::model, models[0]}, records_refusal::model_moved},
	};
	for (const auto& [word, refusal] : words)
		check(refused(with_word(word), refusal, word), "Another bank or model accepted");
	const std::pair<word_case, records_refusal> halves[] = {
		{{0, actor_field::style, left_second.style}, records_refusal::bank_moved},
		{{0, actor_field::row, left_first.row + 1}, records_refusal::pick}, // the same fighter and style in another costume
		{{1, actor_field::fighter, right_first.fighter + 1}, records_refusal::pick},
	};
	const auto boot = fresh(left_first, right_first);
	for (const auto& [half, refusal] : halves)
	{
		auto saved = game2();
		put(saved, half.side, half.offset, half.value, 2);
		check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), refusal, half), "Another style or pick accepted");
	}
}

PBD_TEST(PbdReplayActorRecords, ChecksPlacementForBothSidesBeforeAnythingElse)
{
	auto saved = game2();
	put(saved, 0, 0xc0, left_first.end + 0x100);
	auto boot = fresh(left_first, right_first);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::history,
			  {0, 0xc0, left_first.end + 0x100}),
		"The bad word was not refused");
	boot.loaded[1].bone_root_actor = 0;
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::bone_root,
			  {1, actor_field::bone_root, 0}),
		"A side's words were checked before the other side's bone root");
	put(saved, 1, actor_field::row, right_first.row + 1, 2);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::pick,
			  {1, actor_field::row, right_first.row + 1}),
		"A side's words or bone root were checked before the other side's pick");
	put(saved, 1, actor_field::style, right_second.style, 2);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::bank_moved,
			  {1, actor_field::style, right_second.style}),
		"A side's words were checked before the other side's character change");
}

PBD_TEST(PbdReplayActorRecords, RestoresPointersIntoTheVerifiedFixedAlternateImage)
{
	auto boot = fresh(left_first, right_first);
	for (const auto field : {actor_field::moveset, actor_field::moveset_slots[0], actor_field::moveset_slots[1], actor_field::move_moveset})
		put(boot.held, 0, field, alt);
	put(boot.held, 0, actor_field::fighter, 0x12, 2);
	put(boot.held, 0, actor_field::row, 45, 2);
	boot.loaded[0].image_end = alt + 0x4000;
	auto saved = boot.held;
	const word_case cursor{1, actor_field::reaction_cursor, fixed_left + 0x1846};
	put(saved, cursor.side, cursor.offset, cursor.value);
	put(saved, 1, actor_field::reaction_result, fixed_left + 0x1a0c);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::history,
			  {1, actor_field::reaction_result, fixed_left + 0x1a0c}),
		"An unverified fixed image supplied a record");
	boot.loaded[0].stock_image_end = fixed_left + 0x5000;
	const auto plan = carry::plan_actor_records(saved, boot.held, boot.loaded);
	check(plan.refusal == records_refusal::none && plan.image == saved, "The verified resident pointers did not round trip");
	boot.loaded[0].stock_image_end = fixed_right + 2;
	check(carry::plan_actor_records(saved, boot.held, boot.loaded).refusal == records_refusal::history,
		"A fixed image could extend into its neighbor");
}

PBD_TEST(PbdReplayActorRecords, RestoresTheRecordedBankOfTheVerifiedFixedAlternateImage)
{
	auto boot = fresh(left_second, right_first);
	for (const auto field : {actor_field::moveset, actor_field::moveset_slots[0], actor_field::moveset_slots[1], actor_field::move_moveset})
		put(boot.held, 1, field, alt);
	put(boot.held, 1, actor_field::style, 19, 2);
	put(boot.held, 1, actor_field::fighter, 0x12, 2);
	put(boot.held, 1, actor_field::row, 45, 2);
	boot.loaded[1].image_end = alt + 0x4000;
	auto saved = boot.held;
	const word_case bank{1, actor_field::moveset_slots[1], fixed_right};
	put(saved, bank.side, bank.offset, bank.value);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::bank_word, bank),
		"An unverified fixed image supplied a bank");
	boot.loaded[1].stock_image_end = bank.value + moveset_field::payload - 1;
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::bank_word, bank),
		"A truncated fixed image supplied a bank");
	boot.loaded[1].stock_image_end = fixed_right + 0x7000;
	const auto plan = carry::plan_actor_records(saved, boot.held, boot.loaded);
	check(plan.refusal == records_refusal::none && plan.image == saved, "The resident fixed bank word did not round trip");
	const word_case payload{1, actor_field::moveset_slots[1], bank.value + moveset_field::payload};
	put(saved, payload.side, payload.offset, payload.value);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::bank_word, payload),
		"A bank word accepted an address in the payload");
}

PBD_TEST(PbdReplayActorRecords, RestoresAMirrorMatchThatKeepsAddressesFromThePairingBefore)
{
	// Both fighters use the left slot's image; the words the last pairing left still name the right slot.
	auto boot = fresh(left_first, left_first);
	for (std::uint32_t side = 0; side < 2; ++side)
	{
		for (const auto field : {actor_field::moveset, actor_field::moveset_slots[0], actor_field::moveset_slots[1], actor_field::move_moveset})
			put(boot.held, side, field, fixed_left);
		boot.loaded[side].image_end = fixed_left + 0x9a00;
		boot.loaded[side].stock_image_end = side ? 0 : fixed_left + 0x9a00;
	}
	auto saved = boot.held;
	const word_case kept[] = {{0, 0xbc, fixed_right}, {0, 0xc4, fixed_right + 0x3e14}, {0, 0x2bc, fixed_right + 0x1c46},
		{0, 0x324, fixed_right + 0x2b18}, {1, 0x54, fixed_right}, {1, 0x58, fixed_right}, {1, 0xbc, fixed_right},
		{1, 0xc0, fixed_right + 0x4038}, {1, 0xc4, fixed_right + 0x4038}, {1, 0x7e4, fixed_right + 0x4038},
		{1, 0x818, fixed_right + 0x5a70}, {1, 0x81c, fixed_right + 0x8c1c}, {1, 0x2bc, fixed_left + 0x1c46}};
	for (const auto& word : kept)
		put(saved, word.side, word.offset, word.value);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::bank_word, kept[0]),
		"An undescribed right slot supplied a bank");

	const banks::bank shared{fixed_left, static_cast<std::uint16_t>(left_first.style), fixed_left + 0x9a00};
	boot.loaded[1].stock_image_end = banks::unused_right_slot(shared, shared).image_end;
	const auto plan = carry::plan_actor_records(saved, boot.held, boot.loaded);
	check(plan.refusal == records_refusal::none && plan.image == saved, "The addresses from the last pairing did not round trip");

	const std::pair<word_case, records_refusal> broken[] = {{{1, 0xbc, fixed_right + 0x3e14}, records_refusal::bank_word},
		{{1, 0xc4, alien}, records_refusal::history}, {{1, 0xc4, fixed_right + 0x4039}, records_refusal::history},
		{{1, 0xc4, fixed_right + 0x40}, records_refusal::history}, {{0, 0x2bc, fixed_right + banks::max_bank_span}, records_refusal::history},
		{{0, 0x324, fixed_left + 0x9a00}, records_refusal::history}};
	for (const auto& [word, refusal] : broken)
	{
		auto bad = saved;
		put(bad, word.side, word.offset, word.value);
		check(refused(carry::plan_actor_records(bad, boot.held, boot.loaded), refusal, word), "A broken pointer was accepted");
	}
}

PBD_TEST(PbdReplayActorRecords, RestoresAddressesIntoTheLongerImageOfTheFighterBefore)
{
	// The left slot now holds a shorter image than the one before, and both fighters kept moves of the longer one.
	auto boot = fresh(left_first, right_first);
	for (std::uint32_t side = 0; side < 2; ++side)
	{
		const auto slot = banks::stock_slots[side];
		for (const auto field : {actor_field::moveset, actor_field::moveset_slots[0], actor_field::moveset_slots[1], actor_field::move_moveset})
			put(boot.held, side, field, slot);
		boot.loaded[side].image_end = boot.loaded[side].stock_image_end = slot + 0x9a00;
	}
	auto saved = boot.held;
	const word_case kept[] = {{0, 0xc0, fixed_left + 0x2e130}, {0, 0xc4, fixed_left + 0x2e130}, {0, 0x7e4, fixed_left + 0x2e130},
		{0, 0x818, fixed_left + 0xa198}, {0, 0x81c, fixed_left + 0xa378}, {1, 0xc0, fixed_left + 0x14bf4},
		{1, 0x818, fixed_right + banks::max_bank_span - mem::com_record_span}};
	for (const auto& word : kept)
		put(saved, word.side, word.offset, word.value);
	check(refused(carry::plan_actor_records(saved, boot.held, boot.loaded), records_refusal::history, kept[0]),
		"An unreadable slot supplied a record");

	for (auto& side : boot.loaded)
		side.slot_readable = true;
	const auto plan = carry::plan_actor_records(saved, boot.held, boot.loaded);
	check(plan.refusal == records_refusal::none && plan.image == saved, "The moves of the longer image did not round trip");

	const std::pair<word_case, records_refusal> broken[] = {{{0, 0xc0, alien}, records_refusal::history},
		{{0, 0xc0, archive}, records_refusal::history}, {{0, 0xc0, fixed_left + 0x2e132}, records_refusal::history},
		{{0, 0xc0, fixed_left + 0x40}, records_refusal::history}, {{0, 0xc0, fixed_right + 0x40}, records_refusal::history},
		{{1, 0xc0, fixed_right + banks::max_bank_span - mem::com_record_span + 4}, records_refusal::history},
		{{1, 0xbc, fixed_left + 0x14bf4}, records_refusal::bank_word}};
	for (const auto& [word, refusal] : broken)
	{
		auto bad = saved;
		put(bad, word.side, word.offset, word.value);
		check(refused(carry::plan_actor_records(bad, boot.held, boot.loaded), refusal, word), "A broken pointer was accepted");
	}
}

PBD_TEST(PbdReplayActorRecords, EachRefusalHasItsOwnReason)
{
	using enum records_refusal;
	const std::pair<records_refusal, std::string_view> reasons[] = {
		{context, "native_match_actor_records_context"},
		{bank_moved, "native_match_actor_records_bank"},
		{model_moved, "native_match_actor_records_model"},
		{pick, "native_match_actor_records_pick"},
		{image, "native_match_actor_records_image"},
		{bone_root, "native_match_actor_records_bone_root"},
		{bank_word, "native_match_actor_records_bank_word"},
		{link, "native_match_actor_records_link"},
		{history, "native_match_actor_records_history"},
		{clip, "native_match_actor_records_clip"},
		{extension, "native_match_actor_records_extension"},
		{index, "native_match_actor_records_index"},
		{readback, "native_match_actor_records_readback"},
	};
	std::set<std::string_view> distinct;
	for (const auto& [refusal, reason] : reasons)
	{
		check(carry::refusal_reason(refusal) == reason, "Refusal reason changed");
		distinct.insert(reason);
	}
	check(distinct.size() == std::size(reasons), "Two refusals share a reason");
}
