// Writes the values a recording carried into its game.
#include "stdafx.h"
#include "pbd_direct_match_state.h"
#include "pbd_replay_carry.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

using namespace pbd::direct_match_detail;

namespace
{
	event_fields planar_terms_fields(const pbd::replay_carry::actor_planar_terms& terms)
	{
		return {{"left0Bits", json_value::number(terms.bits[0][0])},
			{"left1Bits", json_value::number(terms.bits[0][1])},
			{"right0Bits", json_value::number(terms.bits[1][0])},
			{"right1Bits", json_value::number(terms.bits[1][1])}};
	}

	event_fields transform_sum_fields(const pbd::replay_carry::actor_transform_sum& sum)
	{
		return {{"leftBits", json_value::number(sum.bits[0])},
			{"rightBits", json_value::number(sum.bits[1])}};
	}

	event_fields descriptor_code_fields(const pbd::replay_carry::actor_descriptor_code& code)
	{
		return {{"leftCode", json_value::number(code.codes[0])},
			{"rightCode", json_value::number(code.codes[1])}};
	}

	event_fields descriptor_deltas_fields(const pbd::replay_carry::actor_descriptor_deltas& deltas)
	{
		return {{"left0Bits", json_value::number(deltas.bits[0][0])},
			{"left1Bits", json_value::number(deltas.bits[0][1])},
			{"right0Bits", json_value::number(deltas.bits[1][0])},
			{"right1Bits", json_value::number(deltas.bits[1][1])}};
	}

	event_fields reaction_cursor_fields(const pbd::replay_carry::actor_reaction_cursor& cursor)
	{
		return {{"leftKind", json_value::number(static_cast<u32>(cursor.ports[0].kind))},
			{"leftIndex", json_value::number(cursor.ports[0].index)},
			{"rightKind", json_value::number(static_cast<u32>(cursor.ports[1].kind))},
			{"rightIndex", json_value::number(cursor.ports[1].index)}};
	}

	event_fields motion_step_fields(const pbd::replay_carry::actor_motion_step& step)
	{
		return {{"leftXBits", json_value::number(step.bits[0][0])},
			{"leftZBits", json_value::number(step.bits[0][1])},
			{"rightXBits", json_value::number(step.bits[1][0])},
			{"rightZBits", json_value::number(step.bits[1][1])}};
	}

	event_fields last_reaction_code_fields(const pbd::replay_carry::actor_last_reaction_code& code)
	{
		return {{"leftCode", json_value::number(code.codes[0])},
			{"rightCode", json_value::number(code.codes[1])}};
	}

	event_fields reaction_conditions_fields(const pbd::replay_carry::actor_reaction_conditions& saved)
	{
		return {{"leftCommand11e", json_value::number(saved.command_11e[0])},
			{"rightCommand11e", json_value::number(saved.command_11e[1])},
			{"leftCommand22", json_value::number(saved.command_22[0])},
			{"rightCommand22", json_value::number(saved.command_22[1])}};
	}

	event_fields descriptor_flag_fields(const pbd::replay_carry::descriptor_flag& flag)
	{
		return {{"descriptor", json_value::number(flag.descriptor)}, {"before", json_value::number(flag.before)},
			{"value", json_value::number(flag.value)}};
	}
} // namespace

bool pbd::direct_match::state::apply_actor_terms(ppu_thread& owner)
{
	if (carry_values.planar)
	{
		if (!pbd::replay_carry::apply_actor_planar_terms(owner, generation, *carry_values.planar))
			return refuse("native_match_actor_planar_context");
		event("native_actor_planar_terms_applied", "", planar_terms_fields, *carry_values.planar);
	}
	if (carry_values.transform_sum)
	{
		if (!pbd::replay_carry::apply_actor_transform_sum(owner, generation, *carry_values.transform_sum))
			return refuse("native_match_actor_transform_sum_context");
		event("native_actor_transform_sum_applied", "", transform_sum_fields, *carry_values.transform_sum);
	}
	if (carry_values.descriptor_code)
	{
		if (!pbd::replay_carry::apply_actor_descriptor_code(owner, generation, *carry_values.descriptor_code))
			return refuse("native_match_actor_descriptor_code_context");
		event("native_actor_descriptor_code_applied", "", descriptor_code_fields, *carry_values.descriptor_code);
	}
	if (carry_values.descriptor_deltas)
	{
		if (!pbd::replay_carry::apply_actor_descriptor_deltas(
				owner, generation, *carry_values.descriptor_deltas))
			return refuse("native_match_actor_descriptor_deltas_context");
		event("native_actor_descriptor_deltas_applied", "", descriptor_deltas_fields, *carry_values.descriptor_deltas);
	}
	return true;
}

bool pbd::direct_match::state::apply_reaction_result(ppu_thread& owner)
{
	if (!carry_values.reaction_result)
		return true;
	if (!pbd::replay_carry::apply_actor_reaction_result(owner, generation, *carry_values.reaction_result))
		return refuse("native_match_actor_reaction_result_context");
	event("native_actor_reaction_result_applied");
	return true;
}

bool pbd::direct_match::state::apply_retained_terms(ppu_thread& owner)
{
	if (carry_values.segment_deltas &&
		!pbd::replay_carry::apply_actor_segment_deltas(owner, generation, *carry_values.segment_deltas))
		return refuse("native_match_actor_segment_deltas_context");
	if ((carry_values.prior_life || carry_values.reaction_scalar || carry_values.previous_blend_weight) &&
		!pbd::replay_carry::apply_actor_retained_scalars(owner, generation, carry_values))
		return refuse("native_match_actor_retained_scalars_context");
	if (carry_values.segment_deltas)
		event("native_actor_segment_deltas_applied");
	if (carry_values.prior_life || carry_values.reaction_scalar || carry_values.previous_blend_weight)
		event("native_actor_retained_scalars_applied");
	return true;
}

bool pbd::direct_match::state::apply_hit_contacts(ppu_thread& owner)
{
	if (!carry_values.hit_contacts)
		return true;
	if (!pbd::replay_carry::apply_actor_hit_contacts(owner, generation, *carry_values.hit_contacts))
		return refuse("native_match_actor_hit_contacts_context");
	event("native_actor_hit_contacts_applied");
	return true;
}

bool pbd::direct_match::state::apply_bone_segments(ppu_thread& owner)
{
	if (!carry_values.bone_segments)
		return true;
	if (!pbd::replay_carry::apply_actor_bone_segments(owner, generation, *carry_values.bone_segments))
		return refuse("native_match_actor_bone_segments_context");
	event("native_actor_bone_segments_applied");
	return true;
}

bool pbd::direct_match::state::apply_reaction_conditions(ppu_thread& owner)
{
	if (!carry_values.reaction_conditions)
		return true;
	const auto& saved = *carry_values.reaction_conditions;
	if (!pbd::replay_carry::apply_actor_reaction_conditions(owner, generation, saved))
		return refuse("native_match_actor_reaction_conditions_context");
	event("native_actor_reaction_conditions_applied", "", reaction_conditions_fields, saved);
	return true;
}

bool pbd::direct_match::state::apply_actor_reactions(ppu_thread& owner)
{
	if (carry_values.reaction_cursor)
	{
		if (!pbd::replay_carry::apply_actor_reaction_cursor(owner, generation, *carry_values.reaction_cursor))
			return refuse("native_match_actor_reaction_cursor_context");
		event("native_actor_reaction_cursor_applied", "", reaction_cursor_fields, *carry_values.reaction_cursor);
	}
	if (carry_values.motion_step)
	{
		if (!pbd::replay_carry::apply_actor_motion_step(owner, generation, *carry_values.motion_step))
			return refuse("native_match_actor_motion_step_context");
		event("native_actor_motion_step_applied", "", motion_step_fields, *carry_values.motion_step);
	}
	if (carry_values.last_reaction_code)
	{
		if (!pbd::replay_carry::apply_actor_last_reaction_code(owner, generation, *carry_values.last_reaction_code))
			return refuse("native_match_actor_last_reaction_code_context");
		event("native_actor_last_reaction_code_applied", "", last_reaction_code_fields, *carry_values.last_reaction_code);
	}
	return apply_reaction_conditions(owner) && apply_reaction_result(owner) && apply_bone_segments(owner) &&
	       apply_hit_contacts(owner) && apply_retained_terms(owner);
}

bool pbd::direct_match::state::apply_descriptor_flag(ppu_thread& owner)
{
	if (carry_values.descriptor_derived_flag)
	{
		if (!pbd::replay_carry::apply_descriptor_derived_flag(
				owner, generation, *carry_values.descriptor_derived_flag))
			return refuse("native_match_descriptor_flag_context");
		event(
			"native_descriptor_flag_applied", "", [&]
			{
				return event_fields{{"value", json_value::number(*carry_values.descriptor_derived_flag)}};
			});
	}
	else
	{
		pbd::replay_carry::descriptor_flag flag;
		if (!pbd::replay_carry::refresh_descriptor_flag(owner, generation, flag))
			return refuse("native_match_descriptor_flag_context");
		event("native_descriptor_flag_refreshed", "", descriptor_flag_fields, flag);
	}
	return true;
}

bool pbd::direct_match::state::apply_actor_records(ppu_thread& owner)
{
	if (!carry_values.records)
		return true;
	u32 changed = 0;
	const auto result = pbd::replay_carry::apply_actor_records(owner, generation, *carry_values.records, changed);
	if (result != pbd::replay_carry::records_refusal::none)
		return refuse(pbd::replay_carry::refusal_reason(result));
	event("native_actor_records_applied", "", [&]
		{
			return event_fields{{"bytesChanged", json_value::number(changed)}};
		});
	return true;
}

// The records go first so the typed carries after them still check, rebuild and read back their own words; written
// last, the records would overwrite those words unchecked. Each fighter keeps its bone-root word (apply_actor_records).
bool pbd::direct_match::state::apply_actor_carry(ppu_thread& owner)
{
	return apply_actor_records(owner) && apply_actor_terms(owner) && apply_actor_reactions(owner) &&
	       apply_descriptor_flag(owner);
}

bool pbd::direct_match::state::carry(ppu_thread& owner, u32 value)
{
	return pbd::replay_native::apply_handicap_options(owner, generation, handicaps[0], handicaps[1]) &&
	       pbd::replay_carry::apply_vs_flow(owner, generation, carry_values) && store(pbd::game_address::round_options, options) &&
	       store(pbd::game_address::rounds_option, rounds_option) && store(pbd::game_address::game_rules, rules) &&
	       store_word(pbd::game_address::round_ordinal, value) && store_word(pbd::game_address::replay_mode_flag, 0);
}
