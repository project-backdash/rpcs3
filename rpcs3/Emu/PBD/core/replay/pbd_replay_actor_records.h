#pragma once

#include "Emu/PBD/core/replay/pbd_replay_carry_types.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

// How the fighters' records go over both actors at the match initializer, apart from the guest memory they are read from
// and written to (pbd_replay_carry.cpp apply_actor_records).
namespace pbd::replay_carry
{
	enum class records_refusal
	{
		none,
		context,     // not the owner at the match initializer, or the actors are not the ones the game uses
		bank_moved,  // a side's records name another COM bank or style than the one its slot holds now
		model_moved, // a side's records name another model object than the one this boot loaded for it
		pick,        // a side's records name another fighter or pick-table row than the one this boot loaded
		image,       // a side's COM image lacks its header, or its clip pairs put its end outside the slot
		bone_root,   // the bone-root object this boot made for a side does not link back to that side's actor
		bank_word,   // a COM-bank word names no loaded bank
		link,        // a link names another object than the other actor, the actor's own contacts or its side flag
		history,     // a move or reaction pointer is misaligned or leaves no whole record (for the cursor, a halfword)
		             // in the payload of a loaded image or a readable slot; a cursor can also point into the executable table
		clip,        // a clip-slot word differs from the pair this boot's image holds for that slot
		extension,   // a mode-extension word is set
		index,       // a field the game takes as an index or a count is past the last one it has
		readback     // the bytes could not be written or did not read back as written
	};
	// The reason a replay is refused with, for each refusal.
	const char* refusal_reason(records_refusal refusal) noexcept;
	// The big-endian word of `size` bytes at `offset` in a side's actor.
	inline std::uint32_t records_word(
		const actor_records& records, std::uint32_t side, std::uint32_t offset, std::uint32_t size = 4) noexcept
	{
		std::uint32_t out = 0;
		for (std::uint32_t at = 0; at < size; ++at)
			out = out << 8 | std::uint32_t{records.bytes[replay_memory::actor_stride * side + offset + at]};
		return out;
	}
	// The words of a side's actor that name what this boot loaded for it: the COM bank and style its COM-slot words
	// point into, its model object, and the fighter and pick-table row they were loaded for.
	struct records_placement
	{
		std::uint32_t bank = 0, style = 0, model = 0, fighter = 0, row = 0;
	};
	inline records_placement placement_of(const actor_records& records, std::uint32_t side) noexcept
	{
		return {records_word(records, side, actor_field::moveset), records_word(records, side, actor_field::style, 2),
			records_word(records, side, actor_field::model), records_word(records, side, actor_field::fighter, 2),
			records_word(records, side, actor_field::row, 2)};
	}
	using clip_pair_words = std::array<std::uint32_t, 2 * moveset_field::clip_pair_count>;
	// What this boot loaded for one side, read beside the actors (apply_actor_records).
	struct loaded_side
	{
		std::uint32_t image_end = 0;       // where its COM image ends (image_end below)
		clip_pair_words clip_pairs{};      // the image's clip pair words as loaded
		std::uint32_t bone_root_actor = 0; // the held bone-root object's link back to its actor
		std::uint32_t stock_image_end = 0; // fixed side image behind an alternate active bank, or a mirror match's unused right slot
		bool slot_readable = false;        // whether the side's whole fixed slot can be read
	};
	// A loaded COM image ends 8 bytes past the highest A word of its clip pairs: the pairs name 8-byte entries, and the
	// last of them closes the image.
	inline std::uint32_t image_end(const clip_pair_words& pairs) noexcept
	{
		std::uint32_t last = 0;
		for (std::size_t at = 0; at < pairs.size(); at += 2)
			last = std::max(last, pairs[at]);
		return last + 8;
	}
	struct records_write
	{
		records_refusal refusal = records_refusal::none;
		// With a refusal: the side and the word of its actor it names, and what the recording holds there. `image` names
		// the COM bank word with the image's end instead, and `bone_root` the bone-root word with the actor it links to.
		std::uint32_t side = 0, offset = 0, value = 0;
		actor_records image;       // without one: what both actors are to hold
		std::uint32_t changed = 0; // and how many of its bytes differ from what they hold now
	};

	// Writes the recording's actor bytes over this boot's actors. A pointer or an index is kept only where its rule allows
	// it; anything else is refused and nothing is written.
	records_write plan_actor_records(
		const actor_records& saved, const actor_records& held, const std::array<loaded_side, 2>& loaded) noexcept;
} // namespace pbd::replay_carry
