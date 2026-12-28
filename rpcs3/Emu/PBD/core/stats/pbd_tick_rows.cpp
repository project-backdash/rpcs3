#include "Emu/PBD/core/stats/pbd_tick_rows.h"

namespace pbd::tick_rows
{
	namespace
	{
		using pbd::bytes::be16;

		// The index of a move pointer in a moveset's move table, or ~0u when it is not one of its moves.
		u32 move_index(u32 pointer, const u8* moveset)
		{
			const u32 table = be32(moveset + moveset_field::moves), count = be32(moveset + moveset_field::move_count);
			if (!table || pointer < table || (pointer - table) % move_field::bytes || (pointer - table) / move_field::bytes >= count)
				return ~0u;
			return (pointer - table) / move_field::bytes;
		}
	} // namespace

	std::array<u32, fighter_words> fighter(const u8* a, const u8* own, const u8* running)
	{
		namespace field = pbd::actor_field;
		const auto word = [a](u32 at)
		{
			return be32(a + at);
		};
		// Two halfwords in one word, the first in its low half.
		const auto halves = [a](u32 low, u32 high)
		{
			return u32{be16(a + low)} | u32{be16(a + high)} << 16;
		};
		const u32 own_set = word(field::moveset), move_set = word(field::move_moveset);
		return {
			word(field::base_x),
			word(field::base_y),
			word(field::base_z),
			halves(field::base_facing, field::side),
			word(field::base_yaw),
			halves(field::fighter, field::row),
			word(field::state),
			own_set,
			move_set,
			// Each moveset's identity: where its move table starts in it, and how many moves it has.
			own ? be32(own + moveset_field::moves) - own_set : ~0u,
			own ? be32(own + moveset_field::move_count) : ~0u,
			running ? be32(running + moveset_field::moves) - move_set : ~0u,
			running ? be32(running + moveset_field::move_count) : ~0u,
			word(field::move),
			running ? move_index(word(field::move), running) : ~0u,
			word(field::move_entry),
			halves(field::frame, field::frame_direction),
			halves(field::move_class, field::queued_class),
			word(field::queued_move),
			halves(field::queued_cursor, field::countdown),
			word(field::live_flags),
			word(field::kept_flags),
			halves(field::contact_level, field::contact_guard),
			u32{a[field::escape_wanted]} | u32{a[field::escape_matched]} << 8 | u32{a[field::escape_latch]} << 16 | u32{a[field::input_facing]} << 24,
			word(field::life),
			word(field::prior_life),
			halves(field::buttons, field::direction_held),
			be16(a + field::direction_changed),
			word(field::previous_held),
			word(field::animation_speed),
			word(field::result),
			word(field::screen_x),
			word(field::last_reaction_code),
			word(field::reaction_result),
			word(field::opponent),
			word(field::selected_contact),
			u32{a[field::controller]} | u32{a[field::input_side]} << 8 | u32{a[field::on_right]} << 16,
			halves(field::queued_target, field::move_target),
			u32{a[field::queue_route]} | u32{be16(a + field::input_lock)} << 16,
			word(field::world_x),
			word(field::world_z),
		};
	}

	row make(u32 tick, std::span<const u32, fact_words> facts, std::span<const std::array<u32, fighter_words>, 2> fighters)
	{
		row r{};
		r[1] = tick;
		for (u32 i = 0; i < fact_words; ++i)
			r[2 + i] = facts[i];
		for (u32 side = 0; side < 2; ++side)
			for (u32 i = 0; i < fighter_words; ++i)
				r[head_words + side * fighter_words + i] = fighters[side][i];
		return r;
	}
} // namespace pbd::tick_rows
