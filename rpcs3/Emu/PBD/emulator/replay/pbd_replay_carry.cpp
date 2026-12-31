#include "stdafx.h"
#include "pbd_replay_carry.h"
#include "Emu/PBD/emulator/game/pbd_guest_call.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "pbd_replay_carry_guard.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"

#include <array>
#include <cmath>
#include <span>
#include <type_traits>

LOG_CHANNEL(pbd_carry_log, "PBD_REPLAY_CARRY");

namespace pbd::replay_carry
{
	namespace mem = pbd::replay_memory;
	namespace
	{
		using pbd::guest_code::body_matches;
		using pbd::guest_memory::word;
		bool vs_history_context(ppu_thread& ppu, u64 generation)
		{
			// The VS flow object's history: after each VS battle the title increments one counter in it and the
			// winning port's count. These are game history, not round score, health, input-clock or allocator state.
			return supported_executable::running() && generation == static_cast<u64>(Emu.GetEmulationIdentifier()) &&
			       get_current_cpu_thread() == &ppu && ppu.id == mem::main_thread && ppu.gpr[2] == mem::toc &&
			       word(mem::flow_mode) == supported_game::versus_mode && word(mem::flow_toc_slot) == mem::flow_mode &&
			       body_matches(mem::history_update) && body_matches(mem::history_initialize);
		}
	} // namespace
	bool vector_access(u32 address, std::array<std::uint32_t, 3>& bits, bool write)
	{
		for (u32 axis = 0; axis < bits.size(); ++axis)
		{
			be_t<u32> word = bits[axis];
			if (!pbd::guest_memory::access(address + 4 * axis, &word, sizeof(word), write))
				return false;
			if (!write)
				bits[axis] = word;
		}
		return true;
	}
	bool actor_context(ppu_thread& ppu, u64 generation, std::span<const mem::body_signature> signatures)
	{
		if (!vs_history_context(ppu, generation) || word(mem::actors_toc_slot) != mem::actors)
			return false;
		for (const auto& signature : signatures)
			if (!body_matches(signature))
				return false;
		return true;
	}
	bool read_vs_match_history(ppu_thread& ppu, u64 generation, vs_match_history& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the VS match history", [&]() -> bool
			{
				if (!vs_history_context(ppu, generation))
					return false;
				be_t<u32> completed{};
				std::array<be_t<u16>, 2> wins{};
				if (!pbd::guest_memory::access(mem::completed_games, &completed, sizeof(completed), false) ||
					!pbd::guest_memory::access(mem::left_wins, &wins[0], sizeof(wins[0]), false) ||
					!pbd::guest_memory::access(mem::right_wins, &wins[1], sizeof(wins[1]), false))
					return false;
				out = {u32{completed}, {u16{wins[0]}, u16{wins[1]}}};
				return true;
			});
	}
	bool read_previous_game_flow(ppu_thread& ppu, u64 generation, previous_game_flow& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the previous game's flow", [&]() -> bool
			{
				if (!vs_history_context(ppu, generation))
					return false;
				previous_game_flow sample;
				for (std::size_t i = 0; i < sample.words.size(); ++i)
				{
					be_t<u32> value{};
					if (!pbd::guest_memory::access(mem::previous_game_flow[i], &value, sizeof(value), false))
						return false;
					sample.words[i] = value;
				}
				out = sample;
				return true;
			});
	}

	namespace
	{
		// A field of each fighter that match initialization keeps, so one game leaves it to the next: its offset in the
		// fighter's record, the routines that store it and its name in the log.
		struct kept_field
		{
			u32 offset;
			std::span<const mem::body_signature> stored_by;
			const char* name;
		};

		// The values a fighter has of a field, one or several in a row.
		template <typename T>
		std::span<T> values_of(T& value)
		{
			return {&value, 1};
		}
		template <typename T, std::size_t N>
		std::span<T> values_of(std::array<T, N>& values)
		{
			return values;
		}

		// Reads or writes the exact bits of `field`, by player port. `ports` holds a value, or an array of them, for each side.
		template <typename Ports>
		bool access_field(const kept_field& field, Ports& ports, bool write)
		{
			for (u32 side = 0; side < ports.size(); ++side)
			{
				u32 address = mem::actors + mem::actor_stride * side + field.offset;
				for (auto& value : values_of(ports[side]))
				{
					be_t<std::remove_reference_t<decltype(value)>> bits = value;
					if (!pbd::guest_memory::access(address, &bits, sizeof(bits), write))
						return false;
					value = bits;
					address += u32{sizeof(bits)};
				}
			}
			return true;
		}

		template <typename Ports>
		bool read_field(ppu_thread& ppu, u64 generation, const kept_field& field, Ports& out) noexcept
		{
			try
			{
				Ports sample{};
				if (!actor_context(ppu, generation, field.stored_by) || !access_field(field, sample, false))
					return false;
				out = sample;
				return true;
			}
			catch (...)
			{
				pbd_carry_log.error("Reading the actor %s failed: %s", field.name, pbd::current_exception_text());
				return false;
			}
		}

		// Writes the saved values at the entry of the match initializer and reads them back.
		template <typename Ports>
		bool apply_field(ppu_thread& ppu, u64 generation, const kept_field& field, Ports saved) noexcept
		{
			try
			{
				Ports observed{};
				return at_game_start(ppu, generation) &&
				       actor_context(ppu, generation, field.stored_by) && access_field(field, saved, true) &&
				       read_field(ppu, generation, field, observed) && observed == saved;
			}
			catch (...)
			{
				pbd_carry_log.error("Writing the actor %s failed: %s", field.name, pbd::current_exception_text());
				return false;
			}
		}

		// Signed quantized terms of the native transform path.
		constexpr std::array planar_routines{mem::planar_x, mem::planar_z};
		constexpr kept_field planar_terms{actor_field::planar, planar_routines, "planar terms"};
		// The transform sum, as float bits.
		constexpr std::array transform_routines{mem::transform_products, mem::transform_sum};
		constexpr kept_field transform_sums{actor_field::transform_sum, transform_routines, "transform sums"};
		// The code the title copies from the fighter's loaded descriptor; the halfword before it is a separate field.
		constexpr std::array descriptor_routines{mem::descriptor_code};
		constexpr kept_field descriptor_codes{actor_field::descriptor_code, descriptor_routines, "descriptor codes"};
		// A pair of 16-bit values the title derives per fighter.
		constexpr std::array delta_routines{mem::descriptor_delta_compute, mem::descriptor_delta_store};
		constexpr kept_field descriptor_deltas{actor_field::descriptor_deltas, delta_routines, "descriptor deltas"};
		// The X/Z motion step, as float bits; two motion paths set it, one of them a step toward a target. The bits are saved
		// exactly, never recomputed from old positions.
		constexpr std::array motion_routines{mem::target_motion, mem::reaction_motion};
		constexpr kept_field motion_steps{actor_field::motion_step, motion_routines, "motion steps"};
	} // namespace
	bool read_actor_planar_terms(ppu_thread& ppu, u64 generation, actor_planar_terms& out) noexcept
	{
		return read_field(ppu, generation, planar_terms, out.bits);
	}
	bool apply_actor_planar_terms(ppu_thread& ppu, u64 generation, const actor_planar_terms& saved) noexcept
	{
		return apply_field(ppu, generation, planar_terms, saved.bits);
	}
	bool read_actor_transform_sum(ppu_thread& ppu, u64 generation, actor_transform_sum& out) noexcept
	{
		return read_field(ppu, generation, transform_sums, out.bits);
	}
	bool apply_actor_transform_sum(ppu_thread& ppu, u64 generation, const actor_transform_sum& saved) noexcept
	{
		return apply_field(ppu, generation, transform_sums, saved.bits);
	}
	bool read_actor_descriptor_code(ppu_thread& ppu, u64 generation, actor_descriptor_code& out) noexcept
	{
		return read_field(ppu, generation, descriptor_codes, out.codes);
	}
	bool apply_actor_descriptor_code(ppu_thread& ppu, u64 generation, const actor_descriptor_code& saved) noexcept
	{
		return apply_field(ppu, generation, descriptor_codes, saved.codes);
	}
	bool read_actor_descriptor_deltas(ppu_thread& ppu, u64 generation, actor_descriptor_deltas& out) noexcept
	{
		return read_field(ppu, generation, descriptor_deltas, out.bits);
	}
	bool apply_actor_descriptor_deltas(ppu_thread& ppu, u64 generation, const actor_descriptor_deltas& saved) noexcept
	{
		return apply_field(ppu, generation, descriptor_deltas, saved.bits);
	}
	bool read_actor_motion_step(ppu_thread& ppu, u64 generation, actor_motion_step& out) noexcept
	{
		return read_field(ppu, generation, motion_steps, out.bits);
	}
	bool apply_actor_motion_step(ppu_thread& ppu, u64 generation, const actor_motion_step& saved) noexcept
	{
		return apply_field(ppu, generation, motion_steps, saved.bits);
	}
	bool read_descriptor_derived_flag(ppu_thread& ppu, u64 generation, u8& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the descriptor-derived flag", [&]() -> bool
			{
				// Save the inherited byte as it is. The current descriptor's byte can differ in the first game.
				if (!vs_history_context(ppu, generation) || word(mem::descriptor_toc_slot) != mem::descriptor_object ||
					word(mem::descriptor_flag_toc_slot) != mem::descriptor_flag ||
					!body_matches(mem::descriptor_flag_derive))
					return false;
				return pbd::guest_memory::access(mem::descriptor_flag, &out, sizeof(out), false);
			});
	}
	bool apply_descriptor_derived_flag(ppu_thread& ppu, u64 generation, u8 saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the descriptor-derived flag", [&]() -> bool
			{
				u8 before = 0, observed = 0;
				return at_game_start(ppu, generation) &&
			           read_descriptor_derived_flag(ppu, generation, before) &&
			           pbd::guest_memory::access(mem::descriptor_flag, &saved, sizeof(saved), true) &&
			           read_descriptor_derived_flag(ppu, generation, observed) && observed == saved;
			});
	}
	bool refresh_descriptor_flag(ppu_thread& ppu, u64 generation, descriptor_flag& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Refreshing the descriptor-derived flag", [&]() -> bool
			{
				// The title derives this byte from the currently loaded descriptor, not from saved replay bytes. The kind-2
			    // initializer does not derive it, so this sets it from the loaded descriptor at that initializer's entry.
				if (!at_game_start(ppu, generation) ||
					word(mem::descriptor_toc_slot) != mem::descriptor_object ||
					word(mem::descriptor_flag_toc_slot) != mem::descriptor_flag ||
					!body_matches(mem::descriptor_flag_derive))
					return false;
				const u32 descriptor = word(mem::descriptor_pointer);
				if (!descriptor || descriptor > 0xffffffdfu)
					return false;
				u8 value = 0, before = 0, observed = 0;
				if (!pbd::guest_memory::access(descriptor + mem::descriptor_flag_offset, &value, 1, false) ||
					!pbd::guest_memory::access(mem::descriptor_flag, &before, 1, false) ||
					!pbd::guest_memory::access(mem::descriptor_flag, &value, 1, true) ||
					!pbd::guest_memory::access(mem::descriptor_flag, &observed, 1, false) || observed != value)
					return false;
				out = {descriptor, before, value};
				return true;
			});
	}
	bool write_vs_match_history(const vs_match_history& saved) noexcept
	{
		be_t<u32> completed = saved.completed_games;
		std::array<be_t<u16>, 2> wins{saved.wins[0], saved.wins[1]};
		be_t<u16> drawn = saved.drawn_games();
		return pbd::guest_memory::access(mem::completed_games, &completed, sizeof(completed), true) &&
		       pbd::guest_memory::access(mem::left_wins, &wins[0], sizeof(wins[0]), true) &&
		       pbd::guest_memory::access(mem::right_wins, &wins[1], sizeof(wins[1]), true) &&
		       pbd::guest_memory::access(mem::drawn_games, &drawn, sizeof(drawn), true);
	}
	bool apply_vs_match_history(ppu_thread& ppu, u64 generation, const vs_match_history& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the VS match history", [&]() -> bool
			{
				vs_match_history observed;
				return owner_ready(ppu, generation) && vs_history_context(ppu, generation) && write_vs_match_history(saved) &&
			           read_vs_match_history(ppu, generation, observed) &&
			           observed.completed_games == saved.completed_games && observed.wins == saved.wins;
			});
	}
	bool apply_vs_flow(ppu_thread& ppu, u64 generation, const game_values& saved) noexcept
	{
		if (saved.history && !apply_vs_match_history(ppu, generation, *saved.history))
			return false;
		if (!saved.flow)
			return true;
		return logging_failure(pbd_carry_log, "Writing the previous game's flow", [&]() -> bool
			{
				if (!owner_ready(ppu, generation) || !vs_history_context(ppu, generation))
					return false;
				for (std::size_t i = 0; i < saved.flow->words.size(); ++i)
				{
					be_t<u32> value = saved.flow->words[i];
					if (!pbd::guest_memory::access(mem::previous_game_flow[i], &value, sizeof(value), true))
						return false;
				}
				previous_game_flow observed;
				return read_previous_game_flow(ppu, generation, observed) && observed.words == saved.flow->words;
			});
	}
	bool read_stage_camera(ppu_thread& ppu, u64 generation, stage_camera& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the stage camera", [&]() -> bool
			{
				stage_camera sample;
				be_t<u32> ko{}, fade{};
				if (!vs_history_context(ppu, generation) ||
					!pbd::guest_memory::access(mem::camera_block, sample.bytes.data(), mem::camera_block_bytes, false) ||
					!pbd::guest_memory::access(mem::ko_camera_variant, &ko, sizeof(ko), false) ||
					!pbd::guest_memory::access(mem::stage_fade_word, &fade, sizeof(fade), false))
					return false;
				sample.ko_variant = ko;
				sample.fade_word = fade;
				out = sample;
				return true;
			});
	}
	bool apply_stage_camera(ppu_thread& ppu, u64 generation, const stage_camera& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the stage camera", [&]() -> bool
			{
				if (!owner_ready(ppu, generation) || !vs_history_context(ppu, generation))
					return false;
				auto image = saved.bytes;
				be_t<u32> ko = saved.ko_variant, fade = saved.fade_word;
				if (!pbd::guest_memory::access(mem::camera_block, image.data(), mem::camera_block_bytes, true) ||
					!pbd::guest_memory::access(mem::ko_camera_variant, &ko, sizeof(ko), true) ||
					!pbd::guest_memory::access(mem::stage_fade_word, &fade, sizeof(fade), true))
					return false;
				stage_camera observed;
				return read_stage_camera(ppu, generation, observed) && observed == saved;
			});
	}
	namespace
	{
		std::optional<float> projection_tangent(ppu_thread& ppu, float angle)
		{
			// This interval stays within the standard camera projection's local tangent calculation. The title's tangent routine
			// takes and returns one float.
			if (!(angle > 0.0f && angle < 0.7853981f))
				return {};
			pbd::guest_call::arguments given;
			given.f1 = angle;
			const auto called = pbd::guest_call::call(ppu, mem::tangent_routine, given);
			const auto tangent = static_cast<float>(called.f1);
			if (!called.done() || !std::isfinite(tangent) || tangent <= 0.0f)
				return {};
			return tangent;
		}
	} // namespace
	bool read_stage_projection(ppu_thread& ppu, u64 generation, stage_projection& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the stage projection", [&]() -> bool
			{
				return vs_history_context(ppu, generation) && capture_projection(guest_memory::read_word, out);
			});
	}
	// An absent old field succeeds without inspecting or changing memory.
	static bool apply_stage_projection(ppu_thread& ppu, u64 generation,
		const std::optional<stage_projection>& saved) noexcept
	{
		if (!saved)
			return true;
		return logging_failure(pbd_carry_log, "Writing the stage projection", [&]() -> bool
			{
				return owner_ready(ppu, generation) && vs_history_context(ppu, generation) &&
			           restore_projection(saved, guest_memory::read_word, [](std::uint32_t address, std::uint32_t bits)
						   {
							   be_t<u32> value = bits;
							   return pbd::guest_memory::access(address, &value, sizeof(value), true);
						   });
			});
	}
	bool apply_match_start_projection(ppu_thread& ppu, u64 generation, const game_values& carry) noexcept
	{
		if (carry.projection)
			return apply_stage_projection(ppu, generation, carry.projection);
		if (!carry.camera || !carry.history || !carry.history->completed_games)
			return true;
		if (!owner_ready(ppu, generation) || !vs_history_context(ppu, generation))
			return true;
		try
		{
			const auto recovered = match_start_projection(carry, guest_memory::read_word,
				[&](float angle)
				{
					return projection_tangent(ppu, angle);
				});
			return apply_stage_projection(ppu, generation, recovered);
		}
		catch (...)
		{
			// The projection is the camera's framing only: a replay that cannot recover it plays on with the game's own.
			pbd_carry_log.warning("Match start camera projection not recovered; the replay keeps the game's own camera");
			return true;
		}
	}
	bool read_background_characters(ppu_thread& ppu, u64 generation, background_characters& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the background characters", [&]() -> bool
			{
				if (!vs_history_context(ppu, generation))
					return false;
				const auto refusal = capture_background(guest_memory::read_word, out);
				if (refusal != background_refusal::none)
				{
					// The table's count as the game holds it, so a refusal says whether the population or one slot failed.
					std::uint32_t count = ~0u;
					guest_memory::read_word(replay_memory::background_count, count);
					pbd_carry_log.error("Background characters refused: %s (count %u, limit %u)", background_refusal_reason(refusal),
						count, replay_memory::background_limit);
				}
				return refusal == background_refusal::none;
			});
	}
	background_refusal apply_background_characters(ppu_thread& ppu, u64 generation,
		const std::optional<background_characters>& saved) noexcept
	{
		if (!saved)
			return background_refusal::none;
		try
		{
			if (!at_game_start(ppu, generation) || !vs_history_context(ppu, generation))
				return background_refusal::context;
			return restore_background(saved, guest_memory::read_word, [](std::uint32_t address, std::uint32_t word)
				{
					be_t<u32> value = word;
					return pbd::guest_memory::access(address, &value, sizeof(value), true);
				});
		}
		catch (...)
		{
			pbd_carry_log.error("Writing the background characters failed: %s", pbd::current_exception_text());
			return background_refusal::access;
		}
	}
	bool read_effect_controller(ppu_thread& ppu, u64 generation, effect_controller& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the effect controller", [&]() -> bool
			{
				effect_controller sample;
				if (!vs_history_context(ppu, generation) ||
					!pbd::guest_memory::access(mem::effect_controller, sample.bytes.data(), mem::effect_controller_bytes, false))
					return false;
				out = sample;
				return true;
			});
	}
	bool apply_effect_controller(ppu_thread& ppu, u64 generation, const effect_controller& saved) noexcept
	{
		return logging_failure(pbd_carry_log, "Writing the effect controller", [&]() -> bool
			{
				if (!owner_ready(ppu, generation) || !vs_history_context(ppu, generation))
					return false;
				auto image = saved.bytes;
				if (!pbd::guest_memory::access(mem::effect_controller, image.data(), mem::effect_controller_bytes, true))
					return false;
				effect_controller observed;
				return read_effect_controller(ppu, generation, observed) && observed == saved;
			});
	}
	bool read_actor_records(ppu_thread& ppu, u64 generation, actor_records& out) noexcept
	{
		return logging_failure(pbd_carry_log, "Reading the actor records", [&]() -> bool
			{
				actor_records sample;
				if (!actor_context(ppu, generation, {}) ||
					!pbd::guest_memory::access(mem::actors, sample.bytes.data(), mem::actor_records_bytes, false))
					return false;
				out = sample;
				return true;
			});
	}
	namespace
	{
		// What this boot loaded for a side: its COM image's clip pairs and end, and the actor its bone-root object links
		// back to. An image without the COM header keeps an end of 0, which the plan refuses once placement has passed.
		loaded_side read_loaded_side(const actor_records& held, u32 side)
		{
			loaded_side out;
			const u32 base = placement_of(held, side).bank;
			std::array<be_t<u32>, 2 * moveset_field::clip_pair_count> pairs{};
			if (word(base + moveset_field::version) == moveset_field::version_value && word(base + moveset_field::magic) == moveset_field::magic_value &&
				pbd::guest_memory::access(base + moveset_field::clip_pairs, pairs.data(), sizeof(pairs), false))
			{
				std::copy(pairs.begin(), pairs.end(), out.clip_pairs.begin());
				out.image_end = image_end(out.clip_pairs);
			}
			out.bone_root_actor = word(records_word(held, side, actor_field::bone_root) + mem::bone_root_actor);
			return out;
		}
		void log_refusal(const actor_records& saved, const actor_records& held, const std::array<loaded_side, 2>& loaded,
			const records_write& write)
		{
			const u32 side = write.side, base = placement_of(held, side).bank, opposing = placement_of(held, 1 - side).bank;
			const auto recorded = placement_of(saved, side), now = placement_of(held, side);
			switch (write.refusal)
			{
			case records_refusal::bank_moved:
			case records_refusal::model_moved:
				pbd_carry_log.error("Side %u records name bank 0x%08x style %u model 0x%08x; it holds bank 0x%08x style %u "
									"model 0x%08x",
					side, recorded.bank, recorded.style, recorded.model, now.bank, now.style, now.model);
				return;
			case records_refusal::pick:
				pbd_carry_log.error("Side %u records name fighter %u row 0x%x; it holds fighter %u row 0x%x", side,
					recorded.fighter, recorded.row, now.fighter, now.row);
				return;
			case records_refusal::image:
				pbd_carry_log.error("Side %u COM image 0x%08x (header 0x%08x 0x%08x) ends at 0x%08x, outside 0x%08x..0x%08x",
					side, base, word(base + moveset_field::version), word(base + moveset_field::magic), write.value, base + moveset_field::payload,
					base + replay_bank_offset::max_bank_span);
				return;
			case records_refusal::bone_root:
				pbd_carry_log.error("Side %u bone-root object 0x%08x names actor 0x%08x, not 0x%08x", side,
					records_word(held, side, actor_field::bone_root), write.value, mem::actors + mem::actor_stride * side);
				return;
			default:
				pbd_carry_log.error("Side %u records word +0x%03x holds 0x%08x (%s); this boot loaded image 0x%08x..0x%08x, "
									"opposing 0x%08x..0x%08x",
					side, write.offset, write.value, refusal_reason(write.refusal), base, loaded[side].image_end, opposing,
					loaded[1 - side].image_end);
			}
		}
	} // namespace
	records_refusal apply_actor_records(ppu_thread& ppu, u64 generation, const actor_records& saved, u32& changed) noexcept
	{
		if (!at_game_start(ppu, generation))
			return records_refusal::context;
		try
		{
			actor_records held;
			if (!read_actor_records(ppu, generation, held))
				return records_refusal::context;
			std::array<loaded_side, 2> loaded{read_loaded_side(held, 0), read_loaded_side(held, 1)};
			const auto stock = read_bank_bases(0).stock;
			for (u32 side = 0; side < 2; ++side)
			{
				loaded[side].stock_image_end = stock[side].image_end;
				loaded[side].slot_readable = vm::check_addr(
					replay_bank_offset::stock_slots[side], vm::page_readable, replay_bank_offset::max_bank_span);
			}
			auto write = plan_actor_records(saved, held, loaded);
			if (write.refusal != records_refusal::none)
			{
				log_refusal(saved, held, loaded, write);
				return write.refusal;
			}
			if (!pbd::guest_memory::access(mem::actors, write.image.bytes.data(), mem::actor_records_bytes, true) ||
				!read_actor_records(ppu, generation, held) || held != write.image)
				return records_refusal::readback;
			changed = write.changed;
			return records_refusal::none;
		}
		catch (...)
		{
			pbd_carry_log.error("Writing the actor records failed: %s", pbd::current_exception_text());
			return records_refusal::context;
		}
	}
} // namespace pbd::replay_carry
