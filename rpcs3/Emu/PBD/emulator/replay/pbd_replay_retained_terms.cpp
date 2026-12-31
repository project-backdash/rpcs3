#include "stdafx.h"
#include "pbd_replay_carry.h"
#include "pbd_replay_carry_guard.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"

LOG_CHANNEL(pbd_carry_log, "PBD_REPLAY_CARRY");

namespace pbd::replay_carry
{
	namespace mem = pbd::replay_memory;
	namespace
	{
		bool condition_halfword(u32 actor, u32 offset, std::uint8_t& value)
		{
			const std::optional<u16> word = guest_memory::read<u16>(actor + offset);
			if (!word || *word > 1)
				return false;
			value = static_cast<std::uint8_t>(*word);
			return true;
		}
		bool write_condition(u32 actor, u32 offset, std::uint8_t value)
		{
			be_t<u16> word = value;
			return value <= 1 && pbd::guest_memory::access(actor + offset, &word, sizeof(word), true);
		}
	} // namespace
	bool read_actor_reaction_conditions(ppu_thread& ppu, u64 generation, actor_reaction_conditions& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor reaction conditions", [&]() -> bool
			{
				constexpr std::array signatures{mem::reaction_conditions_update};
				if (!actor_context(ppu, generation, signatures))
					return false;
				actor_reaction_conditions sample;
				for (u32 side = 0; side < 2; ++side)
				{
					const auto actor = mem::actors + side * mem::actor_stride;
					if (!condition_halfword(actor, actor_field::reaction_command_11e, sample.command_11e[side]) ||
						!condition_halfword(actor, actor_field::reaction_command_22, sample.command_22[side]))
						return false;
				}
				out = sample;
				return true;
			});
	}
	bool apply_actor_reaction_conditions(
		ppu_thread& ppu, u64 generation, const actor_reaction_conditions& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the actor reaction conditions", [&]() -> bool
			{
				actor_reaction_conditions observed;
				if (!at_game_start(ppu, generation) ||
					!read_actor_reaction_conditions(ppu, generation, observed))
					return false;
				for (u32 side = 0; side < 2; ++side)
				{
					const auto actor = mem::actors + side * mem::actor_stride;
					if (!write_condition(actor, actor_field::reaction_command_11e, saved.command_11e[side]) ||
						!write_condition(actor, actor_field::reaction_command_22, saved.command_22[side]))
						return false;
				}
				return read_actor_reaction_conditions(ppu, generation, observed) &&
			           observed.command_11e == saved.command_11e && observed.command_22 == saved.command_22;
			});
	}
	bool read_actor_last_reaction_code(ppu_thread& ppu, u64 generation, actor_last_reaction_code& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor last reaction codes", [&]() -> bool
			{
				constexpr std::array signatures{mem::last_reaction_update};
				if (!actor_context(ppu, generation, signatures))
					return false;
				actor_last_reaction_code sample;
				for (u32 side = 0; side < 2; ++side)
				{
					be_t<u16> code{};
					if (!pbd::guest_memory::access(mem::actors + side * mem::actor_stride + actor_field::last_reaction_code, &code,
							sizeof(code), false))
						return false;
					sample.codes[side] = code;
				}
				out = sample;
				return true;
			});
	}
	bool apply_actor_last_reaction_code(ppu_thread& ppu, u64 generation, const actor_last_reaction_code& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the actor last reaction codes", [&]() -> bool
			{
				actor_last_reaction_code observed;
				if (!at_game_start(ppu, generation) ||
					!read_actor_last_reaction_code(ppu, generation, observed))
					return false;
				for (u32 side = 0; side < 2; ++side)
				{
					be_t<u16> code = saved.codes[side];
					if (!pbd::guest_memory::access(mem::actors + side * mem::actor_stride + actor_field::last_reaction_code, &code,
							sizeof(code), true))
						return false;
				}
				return read_actor_last_reaction_code(ppu, generation, observed) && observed.codes == saved.codes;
			});
	}

	namespace
	{
		bool segment_context(ppu_thread& owner, u64 generation)
		{
			constexpr std::array signatures{mem::bone_segment_start, mem::bone_segment_end};
			if (!actor_context(owner, generation, signatures))
				return false;
			for (u32 side = 0; side < 2; ++side)
			{
				u8 count = 0;
				if (!pbd::guest_memory::access(
						mem::actors + side * mem::actor_stride + actor_field::bone_count, &count, sizeof(count), false) ||
					count > actor_field::bone_segment_count)
					return false;
			}
			return true;
		}
		bool segment_access(actor_bone_segments& saved, bool write)
		{
			for (u32 side = 0; side < saved.ports.size(); ++side)
			{
				for (u32 index = 0; index < saved.ports[side].size(); ++index)
				{
					const u32 address = mem::actors + side * mem::actor_stride + actor_field::bone_segments +
					                    index * actor_field::bone_segment_bytes;
					auto& segment = saved.ports[side][index];
					if (!vector_access(address, segment.start_bits, write) ||
						!vector_access(address + 12, segment.end_bits, write))
						return false;
				}
			}
			return true;
		}
	} // namespace
	bool read_actor_bone_segments(ppu_thread& owner, u64 generation, actor_bone_segments& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor bone segments", [&]() -> bool
			{
				actor_bone_segments sample;
				if (!segment_context(owner, generation) || !segment_access(sample, false))
					return false;
				out = sample;
				return true;
			});
	}
	bool apply_actor_bone_segments(ppu_thread& owner, u64 generation, const actor_bone_segments& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the actor bone segments", [&]() -> bool
			{
				if (!at_game_start(owner, generation) ||
					!segment_context(owner, generation))
					return false;
				auto copy = saved;
				actor_bone_segments observed;
				return segment_access(copy, true) && read_actor_bone_segments(owner, generation, observed) &&
			           observed.ports == saved.ports;
			});
	}

	namespace
	{
		bool contact_context(ppu_thread& owner, u64 generation)
		{
			constexpr std::array signatures{mem::hit_contact_output, mem::hit_contacts_initialize,
				mem::hit_contact_slots};
			return actor_context(owner, generation, signatures);
		}
		bool contact_access(actor_hit_contacts& saved, bool write)
		{
			if (write)
				for (const auto& port : saved.ports)
					for (const auto& contact : port)
						if (contact.sphere_index >= actor_field::hurt_sphere_count)
							return false;
			for (u32 side = 0; side < saved.ports.size(); ++side)
				for (u32 index = 0; index < saved.ports[side].size(); ++index)
				{
					const u32 base = mem::actors + side * mem::actor_stride + actor_field::hit_contacts +
					                 index * actor_field::hit_contact_bytes;
					auto& contact = saved.ports[side][index];
					be_t<u16> sphere = contact.sphere_index;
					if (!vector_access(base + actor_field::hit_contact_end_offset, contact.end_bits, write) ||
						!vector_access(base + actor_field::hit_contact_delta_offset, contact.delta_bits, write) ||
						!pbd::guest_memory::access(base + actor_field::hit_contact_sphere_offset, &sphere, sizeof(sphere), write))
						return false;
					if (!write)
						contact.sphere_index = sphere;
					if (contact.sphere_index >= actor_field::hurt_sphere_count)
						return false;
				}
			return true;
		}
	} // namespace
	bool read_actor_hit_contacts(ppu_thread& owner, u64 generation, actor_hit_contacts& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor hit contacts", [&]() -> bool
			{
				actor_hit_contacts sample;
				if (!contact_context(owner, generation) || !contact_access(sample, false))
					return false;
				out = sample;
				return true;
			});
	}
	bool apply_actor_hit_contacts(ppu_thread& owner, u64 generation, const actor_hit_contacts& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the actor hit contacts", [&]() -> bool
			{
				if (!at_game_start(owner, generation) ||
					!contact_context(owner, generation))
					return false;
				auto copy = saved;
				actor_hit_contacts observed;
				return contact_access(copy, true) && read_actor_hit_contacts(owner, generation, observed) &&
			           observed.ports == saved.ports;
			});
	}

	namespace
	{
		bool retained_context(ppu_thread& owner, u64 generation)
		{
			constexpr std::array signatures{mem::segment_delta_store, mem::segment_delta_copy,
				mem::prior_life_store, mem::reaction_scalar_store, mem::previous_blend_store,
				mem::previous_blend_trigger, mem::previous_blend_read};
			return actor_context(owner, generation, signatures);
		}
		bool retained_word(u32 address, u32& bits, bool write)
		{
			if (!write)
				return guest_memory::read(address, bits);
			be_t<u32> word = bits;
			return pbd::guest_memory::access(address, &word, sizeof(word), true);
		}
		bool delta_access(actor_segment_deltas& saved, bool write)
		{
			for (u32 side = 0; side < saved.ports.size(); ++side)
			{
				const u32 actor = mem::actors + side * mem::actor_stride;
				auto& port = saved.ports[side];
				if (!vector_access(actor + actor_field::segment_delta, port.own_bits, write) ||
					!vector_access(actor + actor_field::copied_segment_delta, port.copied_bits, write))
					return false;
			}
			return true;
		}
		bool scalar_access(actor_retained_scalars& saved, bool write)
		{
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 actor = mem::actors + side * mem::actor_stride;
				if (!retained_word(actor + actor_field::prior_life, saved.prior_life[side], write) ||
					!retained_word(actor + actor_field::reaction_scalar, saved.reaction_scalar[side], write) ||
					!retained_word(actor + actor_field::previous_blend_weight, saved.previous_blend_weight[side], write))
					return false;
			}
			return true;
		}
		bool apply_scalar(u32 offset, const std::optional<actor_scalar_bits>& saved)
		{
			if (!saved)
				return true;
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 address = mem::actors + side * mem::actor_stride + offset;
				u32 word = saved->bits[side], observed = 0;
				if (!retained_word(address, word, true) || !retained_word(address, observed, false) ||
					observed != word)
					return false;
			}
			return true;
		}
	} // namespace
	bool read_actor_segment_deltas(ppu_thread& owner, u64 generation, actor_segment_deltas& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor segment deltas", [&]() -> bool
			{
				actor_segment_deltas sample;
				if (!retained_context(owner, generation) || !delta_access(sample, false))
					return false;
				out = sample;
				return true;
			});
	}
	bool apply_actor_segment_deltas(ppu_thread& owner, u64 generation, const actor_segment_deltas& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the actor segment deltas", [&]() -> bool
			{
				if (!at_game_start(owner, generation) ||
					!retained_context(owner, generation))
					return false;
				auto copy = saved;
				actor_segment_deltas observed;
				return delta_access(copy, true) && read_actor_segment_deltas(owner, generation, observed) &&
			           observed.ports == saved.ports;
			});
	}
	bool read_actor_retained_scalars(ppu_thread& owner, u64 generation, actor_retained_scalars& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor retained scalars", [&]() -> bool
			{
				actor_retained_scalars sample;
				if (!retained_context(owner, generation) || !scalar_access(sample, false))
					return false;
				out = sample;
				return true;
			});
	}
	bool apply_actor_retained_scalars(ppu_thread& owner, u64 generation, const game_values& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the actor retained scalars", [&]() -> bool
			{
				if (!at_game_start(owner, generation) ||
					!retained_context(owner, generation))
					return false;
				return apply_scalar(actor_field::prior_life, saved.prior_life) &&
			           apply_scalar(actor_field::reaction_scalar, saved.reaction_scalar) &&
			           apply_scalar(actor_field::previous_blend_weight, saved.previous_blend_weight);
			});
	}
} // namespace pbd::replay_carry
