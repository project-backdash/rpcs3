#include "Emu/PBD/core/replay/pbd_replay_actor_records.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/replay/pbd_replay_bank_offset.h"

#include <span>

namespace pbd::replay_carry
{
	namespace
	{
		namespace mem = replay_memory;
		namespace bank_offset = replay_bank_offset;

		// How a pointer word is checked before it is written back unchanged. Zero always passes: a fresh actor holds it.
		enum class pointer_rule
		{
			bank,        // the base of an active or verified resident COM image
			other_actor, // the other actor, at its fixed address
			self,        // the actor itself: a hit contact's owner
			contact,     // one of the actor's own two hit contacts
			side_flag,   // the side's own word of the side-flag table
			record,      // a word in the payload of a loaded image or a readable slot, with a whole record before its end
			cursor,      // a halfword in the payload of a loaded image or a readable slot, or in the executable table
			zero         // nothing: a VS game start holds no mode extension
		};
		struct pointer_words
		{
			pointer_rule rule;
			std::span<const std::uint32_t> offsets;
		};
		struct image_bounds
		{
			std::uint32_t base = 0, end = 0;
		};
		struct side_bounds
		{
			std::uint32_t side = 0, self = 0, other = 0;
			image_bounds own, opposing;
			std::array<image_bounds, 2> stock, slots;
		};
		image_bounds stock_bounds(const loaded_side& loaded, std::uint32_t side) noexcept
		{
			const auto base = bank_offset::stock_slots[side];
			if (loaded.stock_image_end < base + moveset_field::payload ||
				loaded.stock_image_end > base + bank_offset::max_bank_span)
				return {};
			return {base, loaded.stock_image_end};
		}
		// A fighter keeps the addresses of its last moves when the next game loads a shorter image into the slot, so they can
		// lie behind that image's end. Every frame's hash covers them, so they are restored exactly. The match does not
		// depend on what they point to, only on being able to read it.
		image_bounds slot_bounds(const loaded_side& loaded, std::uint32_t side) noexcept
		{
			const auto base = bank_offset::stock_slots[side];
			return loaded.slot_readable ? image_bounds{base, base + bank_offset::max_bank_span} : image_bounds{};
		}
		bool in_payload(std::uint32_t value, image_bounds image, std::uint32_t alignment, std::uint32_t reach) noexcept
		{
			return value % alignment == 0 && value >= std::uint64_t{image.base} + moveset_field::payload &&
			       std::uint64_t{value} + reach <= image.end;
		}
		bool in_executable_table(std::uint32_t value) noexcept
		{
			return value % bank_offset::cursor_alignment == 0 && value >= bank_offset::executable_table &&
			       std::uint64_t{value} + bank_offset::cursor_alignment <=
			           bank_offset::executable_table + bank_offset::executable_table_bytes;
		}
		bool allowed(pointer_rule rule, std::uint32_t value, const side_bounds& at) noexcept
		{
			const auto in_loaded = [&](std::uint32_t alignment, std::uint32_t reach)
			{
				return in_payload(value, at.own, alignment, reach) || in_payload(value, at.opposing, alignment, reach) ||
				       in_payload(value, at.stock[0], alignment, reach) || in_payload(value, at.stock[1], alignment, reach) ||
				       in_payload(value, at.slots[0], alignment, reach) || in_payload(value, at.slots[1], alignment, reach);
			};
			const std::uint32_t first_contact = at.self + actor_field::hit_contacts;
			switch (rule)
			{
			case pointer_rule::bank:
				return !value || value == at.own.base || value == at.opposing.base ||
				       value == at.stock[0].base || value == at.stock[1].base;
			case pointer_rule::other_actor: return !value || value == at.other;
			case pointer_rule::self: return !value || value == at.self;
			case pointer_rule::contact:
				return !value || value == first_contact || value == first_contact + actor_field::hit_contact_bytes;
			case pointer_rule::side_flag: return !value || value == mem::side_flags + 4 * at.side;
			case pointer_rule::record: return !value || in_loaded(bank_offset::result_alignment, mem::com_record_span);
			case pointer_rule::cursor:
				return !value || in_loaded(bank_offset::cursor_alignment, bank_offset::cursor_alignment) ||
				       in_executable_table(value);
			default: return !value;
			}
		}
		records_refusal refusal_of(pointer_rule rule) noexcept
		{
			switch (rule)
			{
			case pointer_rule::bank: return records_refusal::bank_word;
			case pointer_rule::record:
			case pointer_rule::cursor: return records_refusal::history;
			case pointer_rule::zero: return records_refusal::extension;
			default: return records_refusal::link;
			}
		}
		bool refuse(records_write& out, records_refusal refusal, std::uint32_t side, std::uint32_t offset,
			std::uint32_t value) noexcept
		{
			out.refusal = refusal;
			out.side = side;
			out.offset = offset;
			out.value = value;
			return true;
		}
		// Placement and pick: a side whose records name another bank, style, model, fighter or row than it holds now.
		bool refuse_placement(
			const actor_records& saved, const actor_records& held, std::uint32_t side, records_write& out) noexcept
		{
			const auto recorded = placement_of(saved, side), now = placement_of(held, side);
			if (recorded.bank != now.bank)
				return refuse(out, records_refusal::bank_moved, side, actor_field::moveset, recorded.bank);
			if (recorded.style != now.style)
				return refuse(out, records_refusal::bank_moved, side, actor_field::style, recorded.style);
			if (recorded.model != now.model)
				return refuse(out, records_refusal::model_moved, side, actor_field::model, recorded.model);
			if (recorded.fighter != now.fighter)
				return refuse(out, records_refusal::pick, side, actor_field::fighter, recorded.fighter);
			if (recorded.row != now.row)
				return refuse(out, records_refusal::pick, side, actor_field::row, recorded.row);
			return false;
		}
		// The fields the game takes as an index into its tables, or as a count of them: the side and the controller port, of
		// which there are two, the hits the running move has listed, the bone segments in use and the sphere each hit contact
		// names.
		bool refuse_indices(const actor_records& saved, std::uint32_t side, records_write& out) noexcept
		{
			struct index_field
			{
				std::uint32_t offset, size, first, last;
			};
			constexpr std::uint32_t last_sphere = actor_field::hurt_sphere_count - 1,
									sphere = actor_field::hit_contacts + actor_field::hit_contact_sphere_offset;
			const index_field fields[] = {{actor_field::side, 2, side, side}, {actor_field::port, 2, 0, 1},
				{actor_field::hit_list_count, 2, 0, actor_field::hit_list_last},
				{actor_field::bone_count, 1, 0, actor_field::bone_segment_count}, {sphere, 2, 0, last_sphere},
				{sphere + actor_field::hit_contact_bytes, 2, 0, last_sphere}};
			for (const auto& at : fields)
				if (const auto value = records_word(saved, side, at.offset, at.size); value < at.first || value > at.last)
					return refuse(out, records_refusal::index, side, at.offset, value);
			return false;
		}
		// What this boot loaded for a side: an image that ends inside its slot, and a bone-root object of its own.
		bool refuse_loaded(
			const actor_records& held, std::uint32_t side, const loaded_side& loaded, records_write& out) noexcept
		{
			const std::uint64_t base = placement_of(held, side).bank;
			if (loaded.image_end < base + moveset_field::payload || loaded.image_end > base + bank_offset::max_bank_span)
				return refuse(out, records_refusal::image, side, actor_field::moveset, loaded.image_end);
			if (loaded.bone_root_actor != mem::actors + mem::actor_stride * side)
				return refuse(out, records_refusal::bone_root, side, actor_field::bone_root, loaded.bone_root_actor);
			return false;
		}
		// Each clip slot holds, word for word, the pair of this boot's list that the loader copies into it. Any other
		// value is a pair of an earlier image or of the other side's, whose memory this boot may have refilled.
		bool refuse_clips(
			const actor_records& saved, std::uint32_t side, const loaded_side& loaded, records_write& out) noexcept
		{
			for (std::uint32_t slot = 0; slot < actor_field::clip_slot_pairs.size(); ++slot)
				for (std::uint32_t word = 0; word < 2; ++word)
				{
					const auto offset = actor_field::clip_slots + actor_field::clip_slot_bytes * slot + 4 * word;
					const auto value = records_word(saved, side, offset);
					if (value != loaded.clip_pairs[2 * actor_field::clip_slot_pairs[slot] + word])
						return refuse(out, records_refusal::clip, side, offset, value);
				}
			return false;
		}
		bool refuse_words(const actor_records& saved, const actor_records& held, std::uint32_t side,
			const std::array<loaded_side, 2>& loaded, records_write& out) noexcept
		{
			const side_bounds at{side, mem::actors + mem::actor_stride * side, mem::actors + mem::actor_stride * (1 - side),
				{placement_of(held, side).bank, loaded[side].image_end},
				{placement_of(held, 1 - side).bank, loaded[1 - side].image_end},
				{stock_bounds(loaded[0], 0), stock_bounds(loaded[1], 1)},
				{slot_bounds(loaded[0], 0), slot_bounds(loaded[1], 1)}};
			constexpr std::uint32_t banks[] = {actor_field::moveset_slots[0], actor_field::moveset_slots[1], actor_field::move_moveset},
									others[] = {actor_field::opponent, actor_field::interaction, actor_field::partner},
									owners[] = {actor_field::hit_contacts, actor_field::hit_contacts + actor_field::hit_contact_bytes},
									selected[] = {actor_field::selected_contact}, flag[] = {actor_field::side_flag},
									reactions[] = {actor_field::reaction_entry, actor_field::reaction_result},
									cursor[] = {actor_field::reaction_cursor};
			const pointer_words checks[] = {{pointer_rule::bank, banks}, {pointer_rule::other_actor, others},
				{pointer_rule::self, owners}, {pointer_rule::contact, selected}, {pointer_rule::side_flag, flag},
				{pointer_rule::record, actor_field::move_records}, {pointer_rule::record, reactions},
				{pointer_rule::cursor, cursor}, {pointer_rule::zero, actor_field::mode_extension}};
			for (const auto& [rule, offsets] : checks)
				for (const auto offset : offsets)
					if (const auto value = records_word(saved, side, offset); !allowed(rule, value, at))
						return refuse(out, refusal_of(rule), side, offset, value);
			return refuse_clips(saved, side, loaded[side], out);
		}
	} // namespace

	const char* refusal_reason(records_refusal refusal) noexcept
	{
		switch (refusal)
		{
		case records_refusal::bank_moved: return "native_match_actor_records_bank";
		case records_refusal::model_moved: return "native_match_actor_records_model";
		case records_refusal::pick: return "native_match_actor_records_pick";
		case records_refusal::image: return "native_match_actor_records_image";
		case records_refusal::bone_root: return "native_match_actor_records_bone_root";
		case records_refusal::bank_word: return "native_match_actor_records_bank_word";
		case records_refusal::link: return "native_match_actor_records_link";
		case records_refusal::history: return "native_match_actor_records_history";
		case records_refusal::clip: return "native_match_actor_records_clip";
		case records_refusal::extension: return "native_match_actor_records_extension";
		case records_refusal::index: return "native_match_actor_records_index";
		case records_refusal::readback: return "native_match_actor_records_readback";
		default: return "native_match_actor_records_context";
		}
	}

	records_write plan_actor_records(
		const actor_records& saved, const actor_records& held, const std::array<loaded_side, 2>& loaded) noexcept
	{
		records_write out;
		out.image = saved;
		for (std::uint32_t side = 0; side < 2; ++side)
			if (refuse_placement(saved, held, side, out))
				return out;
		for (std::uint32_t side = 0; side < 2; ++side)
			if (refuse_loaded(held, side, loaded[side], out))
				return out;
		for (std::uint32_t side = 0; side < 2; ++side)
			if (refuse_indices(saved, side, out) || refuse_words(saved, held, side, loaded, out))
				return out;
		for (std::uint32_t side = 0; side < 2; ++side)
		{
			const auto bone_root = replay_memory::actor_stride * side + actor_field::bone_root;
			std::copy_n(held.bytes.begin() + bone_root, 4, out.image.bytes.begin() + bone_root);
		}
		for (std::size_t at = 0; at < out.image.bytes.size(); ++at)
			if (out.image.bytes[at] != held.bytes[at])
				++out.changed;
		return out;
	}
} // namespace pbd::replay_carry
