#pragma once

// Actor carry readers and writes; included by the native carry implementation.
namespace pbd::replay_carry
{
	namespace
	{
		bool actor_planar_context(ppu_thread& ppu, u64 generation)
		{
			// The native transform path stores signed quantized planar terms that survive match initialization.
			return vs_history_context(ppu, generation) && word(mem::actors_toc_slot) == mem::actors &&
			       body_matches(mem::planar_x) && body_matches(mem::planar_z);
		}
	} // namespace
	bool read_actor_planar_terms(ppu_thread& ppu, u64 generation, actor_planar_terms& out) noexcept
	{
		try
		{
			if (!actor_planar_context(ppu, generation))
				return false;
			actor_planar_terms sample;
			for (u32 side = 0; side < 2; ++side)
				for (u32 term = 0; term < 2; ++term)
					sample.bits[side][term] =
						word(mem::actors + mem::actor_stride * side + mem::actor_planar + 4 * term);
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_actor_planar_terms(ppu_thread& ppu, u64 generation, const actor_planar_terms& saved) noexcept
	{
		try
		{
			if (!owner_ready(ppu, generation) || ppu.cia != mem::match_initialize || ppu.gpr[3] != 2 ||
				!actor_planar_context(ppu, generation))
				return false;
			for (u32 side = 0; side < 2; ++side)
				for (u32 term = 0; term < 2; ++term)
				{
					const u32 address = mem::actors + mem::actor_stride * side + mem::actor_planar + 4 * term;
					be_t<u32> value = saved.bits[side][term];
					if (!vm::try_access(address, &value, sizeof(value), true) ||
						word(address) != saved.bits[side][term])
						return false;
				}
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	namespace
	{
		bool actor_transform_context(ppu_thread& ppu, u64 generation)
		{
			// The native transform sum survives initialization and is stored as exact float bits by player port.
			return vs_history_context(ppu, generation) && word(mem::actors_toc_slot) == mem::actors &&
			       body_matches(mem::transform_products) && body_matches(mem::transform_sum);
		}
	} // namespace
	bool read_actor_transform_sum(ppu_thread& ppu, u64 generation, actor_transform_sum& out) noexcept
	{
		try
		{
			if (!actor_transform_context(ppu, generation))
				return false;
			actor_transform_sum sample;
			for (u32 side = 0; side < 2; ++side)
			{
				be_t<u32> value{};
				if (!vm::try_access(mem::actors + mem::actor_stride * side + mem::actor_transform_sum, &value,
						sizeof(value), false))
					return false;
				sample.bits[side] = value;
			}
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_actor_transform_sum(ppu_thread& ppu, u64 generation, const actor_transform_sum& saved) noexcept
	{
		try
		{
			actor_transform_sum observed;
			if (!owner_ready(ppu, generation) || ppu.cia != mem::match_initialize || ppu.gpr[3] != 2 ||
				!actor_transform_context(ppu, generation))
				return false;
			for (u32 side = 0; side < 2; ++side)
			{
				be_t<u32> value = saved.bits[side];
				if (!vm::try_access(
						mem::actors + mem::actor_stride * side + mem::actor_transform_sum, &value, sizeof(value), true))
					return false;
			}
			return read_actor_transform_sum(ppu, generation, observed) && observed.bits == saved.bits;
		}
		catch (...)
		{
			return false;
		}
	}
	namespace
	{
		bool actor_descriptor_context(ppu_thread& ppu, u64 generation)
		{
			// Each fighter's descriptor code, which the title copies from that fighter's loaded descriptor, by player port.
			// Match initialization preserves this descriptor code; the halfword before it is a separate field.
			return vs_history_context(ppu, generation) && word(mem::actors_toc_slot) == mem::actors &&
			       body_matches(mem::descriptor_code);
		}
	} // namespace
	bool read_actor_descriptor_code(ppu_thread& ppu, u64 generation, actor_descriptor_code& out) noexcept
	{
		try
		{
			if (!actor_descriptor_context(ppu, generation))
				return false;
			actor_descriptor_code sample;
			for (u32 side = 0; side < 2; ++side)
			{
				be_t<u16> code{};
				if (!vm::try_access(mem::actors + mem::actor_stride * side + mem::actor_descriptor_code, &code,
						sizeof(code), false))
					return false;
				sample.codes[side] = code;
			}
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_actor_descriptor_code(ppu_thread& ppu, u64 generation, const actor_descriptor_code& saved) noexcept
	{
		try
		{
			actor_descriptor_code observed;
			if (!owner_ready(ppu, generation) || ppu.cia != mem::match_initialize || ppu.gpr[3] != 2 ||
				!actor_descriptor_context(ppu, generation))
				return false;
			for (u32 side = 0; side < 2; ++side)
			{
				be_t<u16> code = saved.codes[side];
				if (!vm::try_access(
						mem::actors + mem::actor_stride * side + mem::actor_descriptor_code, &code, sizeof(code), true))
					return false;
			}
			return read_actor_descriptor_code(ppu, generation, observed) && observed.codes == saved.codes;
		}
		catch (...)
		{
			return false;
		}
	}
	namespace
	{
		bool actor_descriptor_deltas_context(ppu_thread& ppu, u64 generation)
		{
			// A retained pair of 16-bit values the title derives per fighter, carried into a later game's replay.
			return vs_history_context(ppu, generation) && word(mem::actors_toc_slot) == mem::actors &&
			       body_matches(mem::descriptor_delta_compute) && body_matches(mem::descriptor_delta_store);
		}
	} // namespace
	bool read_actor_descriptor_deltas(ppu_thread& ppu, u64 generation, actor_descriptor_deltas& out) noexcept
	{
		try
		{
			if (!actor_descriptor_deltas_context(ppu, generation))
				return false;
			actor_descriptor_deltas sample;
			for (u32 side = 0; side < 2; ++side)
				for (u32 term = 0; term < 2; ++term)
				{
					be_t<u16> value{};
					if (!vm::try_access(
							mem::actors + mem::actor_stride * side + mem::actor_descriptor_deltas + 2 * term, &value,
							sizeof(value), false))
						return false;
					sample.bits[side][term] = value;
				}
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_actor_descriptor_deltas(ppu_thread& ppu, u64 generation, const actor_descriptor_deltas& saved) noexcept
	{
		try
		{
			actor_descriptor_deltas observed;
			if (!owner_ready(ppu, generation) || ppu.cia != mem::match_initialize || ppu.gpr[3] != 2 ||
				!actor_descriptor_deltas_context(ppu, generation))
				return false;
			for (u32 side = 0; side < 2; ++side)
				for (u32 term = 0; term < 2; ++term)
				{
					be_t<u16> value = saved.bits[side][term];
					if (!vm::try_access(
							mem::actors + mem::actor_stride * side + mem::actor_descriptor_deltas + 2 * term, &value,
							sizeof(value), true))
						return false;
				}
			return read_actor_descriptor_deltas(ppu, generation, observed) && observed.bits == saved.bits;
		}
		catch (...)
		{
			return false;
		}
	}
	namespace
	{
		bool actor_motion_context(ppu_thread& ppu, u64 generation)
		{
			// Each fighter's X/Z motion step, as float bits; two motion paths set it, one of them a step toward a target.
			// Save the exact bits, never recompute old positions.
			return vs_history_context(ppu, generation) && word(mem::actors_toc_slot) == mem::actors &&
			       body_matches(mem::target_motion) && body_matches(mem::reaction_motion);
		}
	} // namespace
	bool read_actor_motion_step(ppu_thread& ppu, u64 generation, actor_motion_step& out) noexcept
	{
		try
		{
			if (!actor_motion_context(ppu, generation))
				return false;
			actor_motion_step sample;
			for (u32 side = 0; side < 2; ++side)
				for (u32 term = 0; term < 2; ++term)
				{
					be_t<u32> value{};
					if (!vm::try_access(mem::actors + mem::actor_stride * side + mem::actor_motion_step + 4 * term,
							&value, sizeof(value), false))
						return false;
					sample.bits[side][term] = value;
				}
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_actor_motion_step(ppu_thread& ppu, u64 generation, const actor_motion_step& saved) noexcept
	{
		try
		{
			if (!owner_ready(ppu, generation) || ppu.cia != mem::match_initialize || ppu.gpr[3] != 2 ||
				!actor_motion_context(ppu, generation))
				return false;
			for (u32 side = 0; side < 2; ++side)
				for (u32 term = 0; term < 2; ++term)
				{
					be_t<u32> value = saved.bits[side][term];
					if (!vm::try_access(mem::actors + mem::actor_stride * side + mem::actor_motion_step + 4 * term,
							&value, sizeof(value), true))
						return false;
				}
			actor_motion_step observed;
			return read_actor_motion_step(ppu, generation, observed) && observed.bits == saved.bits;
		}
		catch (...)
		{
			return false;
		}
	}
	bool read_descriptor_derived_flag(ppu_thread& ppu, u64 generation, u8& out) noexcept
	{
		try
		{
			// Save the inherited byte as it is. The current descriptor's byte can differ in the first game.
			if (!vs_history_context(ppu, generation) || word(mem::descriptor_toc_slot) != mem::descriptor_object ||
				word(mem::descriptor_flag_toc_slot) != mem::descriptor_flag ||
				!body_matches(mem::descriptor_flag_derive))
				return false;
			return vm::try_access(mem::descriptor_flag, &out, sizeof(out), false);
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_descriptor_derived_flag(ppu_thread& ppu, u64 generation, u8 saved) noexcept
	{
		try
		{
			u8 before = 0, observed = 0;
			return owner_ready(ppu, generation) && ppu.cia == mem::match_initialize && ppu.gpr[3] == 2 &&
			       read_descriptor_derived_flag(ppu, generation, before) &&
			       vm::try_access(mem::descriptor_flag, &saved, sizeof(saved), true) &&
			       read_descriptor_derived_flag(ppu, generation, observed) && observed == saved;
		}
		catch (...)
		{
			return false;
		}
	}
	bool refresh_descriptor_flag(ppu_thread& ppu, u64 generation, descriptor_flag& out) noexcept
	{
		try
		{
			// The title derives this byte from the currently loaded descriptor, not from saved replay bytes. The kind-2
			// initializer does not derive it, so this sets it from the loaded descriptor at that initializer's entry.
			if (!owner_ready(ppu, generation) || ppu.cia != mem::match_initialize || ppu.gpr[3] != 2 ||
				word(mem::descriptor_toc_slot) != mem::descriptor_object ||
				word(mem::descriptor_flag_toc_slot) != mem::descriptor_flag ||
				!body_matches(mem::descriptor_flag_derive))
				return false;
			const u32 descriptor = word(mem::descriptor_pointer);
			if (!descriptor || descriptor > 0xffffffdfu)
				return false;
			u8 value = 0, before = 0, observed = 0;
			if (!vm::try_access(descriptor + mem::descriptor_flag_offset, &value, 1, false) ||
				!vm::try_access(mem::descriptor_flag, &before, 1, false) ||
				!vm::try_access(mem::descriptor_flag, &value, 1, true) ||
				!vm::try_access(mem::descriptor_flag, &observed, 1, false) || observed != value)
				return false;
			out = {descriptor, before, value};
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
}
