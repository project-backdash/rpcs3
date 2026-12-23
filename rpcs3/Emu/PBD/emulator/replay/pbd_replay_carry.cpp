#include "stdafx.h"
#include "pbd_replay_carry.h"
#include "Emu/PBD/emulator/game/pbd_guest_call.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "pbd_replay_carry_guard.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Crypto/sha256.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"

#include <string>
#include <vector>

LOG_CHANNEL(pbd_carry_log, "PBD_REPLAY_CARRY");

namespace pbd::replay_carry
{
	namespace mem = pbd::replay_memory;
	namespace
	{
		bool supported() noexcept
		{
			return Emu.GetTitleID() == mem::title_id && Emu.GetExecutableHash() == mem::executable_hash;
		}
		u32 word(u32 address) noexcept
		{
			be_t<u32> value{};
			return vm::try_access(address, &value, sizeof(value), false) ? u32{value} : ~0u;
		}
		bool body_matches(const mem::body_signature& signature)
		{
			std::vector<u8> data(signature.bytes);
			std::array<u8, 32> hash{};
			if (!vm::try_access(signature.address, data.data(), signature.bytes, false) ||
				mbedtls_sha256_ret(data.data(), signature.bytes, hash.data(), 0))
				return false;
			std::string actual;
			for (const u8 value : hash)
				actual += fmt::format("%02x", value);
			return actual == signature.sha256;
		}
		bool vs_history_context(ppu_thread& ppu, u64 generation)
		{
			// The VS flow object's history: after each battle in mode 4 the title increments one counter in it and the
			// winning port's count. These are game history, not round score, health, input-clock or allocator state.
			return supported() && generation == static_cast<u64>(Emu.GetEmulationIdentifier()) &&
			       get_current_cpu_thread() == &ppu && ppu.id == mem::main_thread && ppu.gpr[2] == mem::toc &&
			       word(mem::flow_mode) == 4 && word(mem::flow_toc_slot) == mem::flow_mode &&
			       body_matches(mem::history_update) && body_matches(mem::history_initialize);
		}
	} // namespace
	bool vector_access(u32 address, std::array<std::uint32_t, 3>& bits, bool write)
	{
		for (u32 axis = 0; axis < bits.size(); ++axis)
		{
			be_t<u32> word = bits[axis];
			if (!vm::try_access(address + 4 * axis, &word, sizeof(word), write))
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
		try
		{
			if (!vs_history_context(ppu, generation))
				return false;
			be_t<u32> completed{};
			std::array<be_t<u16>, 2> wins{};
			if (!vm::try_access(mem::completed_games, &completed, sizeof(completed), false) ||
				!vm::try_access(mem::left_wins, &wins[0], sizeof(wins[0]), false) ||
				!vm::try_access(mem::right_wins, &wins[1], sizeof(wins[1]), false))
				return false;
			out = {u32{completed}, {u16{wins[0]}, u16{wins[1]}}};
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	bool read_previous_game_flow(ppu_thread& ppu, u64 generation, previous_game_flow& out) noexcept
	{
		try
		{
			if (!vs_history_context(ppu, generation))
				return false;
			previous_game_flow sample;
			for (std::size_t i = 0; i < sample.words.size(); ++i)
			{
				be_t<u32> value{};
				if (!vm::try_access(mem::previous_game_flow[i], &value, sizeof(value), false))
					return false;
				sample.words[i] = value;
			}
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
}

#include "pbd_replay_carry_actor.h"

namespace pbd::replay_carry
{
	bool write_vs_match_history(const vs_match_history& saved) noexcept
	{
		be_t<u32> completed = saved.completed_games;
		std::array<be_t<u16>, 2> wins{saved.wins[0], saved.wins[1]};
		be_t<u16> drawn = saved.drawn_games();
		return vm::try_access(mem::completed_games, &completed, sizeof(completed), true) &&
		       vm::try_access(mem::left_wins, &wins[0], sizeof(wins[0]), true) &&
		       vm::try_access(mem::right_wins, &wins[1], sizeof(wins[1]), true) &&
		       vm::try_access(mem::drawn_games, &drawn, sizeof(drawn), true);
	}
	bool apply_vs_match_history(ppu_thread& ppu, u64 generation, const vs_match_history& saved) noexcept
	{
		try
		{
			vs_match_history observed;
			return owner_ready(ppu, generation) && vs_history_context(ppu, generation) && write_vs_match_history(saved) &&
			       read_vs_match_history(ppu, generation, observed) &&
			       observed.completed_games == saved.completed_games && observed.wins == saved.wins;
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_vs_flow(ppu_thread& ppu, u64 generation, const game_values& saved) noexcept
	{
		if (saved.history && !apply_vs_match_history(ppu, generation, *saved.history))
			return false;
		if (!saved.flow)
			return true;
		try
		{
			if (!owner_ready(ppu, generation) || !vs_history_context(ppu, generation))
				return false;
			for (std::size_t i = 0; i < saved.flow->words.size(); ++i)
			{
				be_t<u32> value = saved.flow->words[i];
				if (!vm::try_access(mem::previous_game_flow[i], &value, sizeof(value), true))
					return false;
			}
			previous_game_flow observed;
			return read_previous_game_flow(ppu, generation, observed) && observed.words == saved.flow->words;
		}
		catch (...)
		{
			return false;
		}
	}
	bool read_stage_camera(ppu_thread& ppu, u64 generation, stage_camera& out) noexcept
	{
		try
		{
			stage_camera sample;
			be_t<u32> ko{}, fade{};
			if (!vs_history_context(ppu, generation) ||
				!vm::try_access(mem::camera_block, sample.bytes.data(), mem::camera_block_bytes, false) ||
				!vm::try_access(mem::ko_camera_variant, &ko, sizeof(ko), false) ||
				!vm::try_access(mem::stage_fade_word, &fade, sizeof(fade), false))
				return false;
			sample.ko_variant = ko;
			sample.fade_word = fade;
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_stage_camera(ppu_thread& ppu, u64 generation, const stage_camera& saved) noexcept
	{
		try
		{
			if (!owner_ready(ppu, generation) || !vs_history_context(ppu, generation))
				return false;
			auto image = saved.bytes;
			be_t<u32> ko = saved.ko_variant, fade = saved.fade_word;
			if (!vm::try_access(mem::camera_block, image.data(), mem::camera_block_bytes, true) ||
				!vm::try_access(mem::ko_camera_variant, &ko, sizeof(ko), true) ||
				!vm::try_access(mem::stage_fade_word, &fade, sizeof(fade), true))
				return false;
			stage_camera observed;
			return read_stage_camera(ppu, generation, observed) && observed == saved;
		}
		catch (...)
		{
			return false;
		}
	}
	namespace
	{
		bool read_carry_word(std::uint32_t address, std::uint32_t& out)
		{
			be_t<u32> value{};
			if (!vm::try_access(address, &value, sizeof(value), false))
				return false;
			out = value;
			return true;
		}

		std::optional<float> projection_tangent(ppu_thread& ppu, float angle)
		{
			// This interval stays within the standard camera projection's local tangent calculation. The title's tangent routine
			// takes and returns one float and uses only its caller's stack, so a scratch frame below the top is enough.
			if (!(angle > 0.0f && angle < 0.7853981f))
				return {};
			constexpr u32 scratch_bytes = 0x400;
			const u64 top = ppu.gpr[1] & ~u64{15};
			if (ppu.gpr[1] > 0xffffffffu || top < u64{ppu.stack_addr} + scratch_bytes ||
				top > u64{ppu.stack_addr} + ppu.stack_size)
				return {};
			pbd::guest_call::restore_scope<scratch_bytes> restore(ppu, static_cast<u32>(top - scratch_bytes));
			if (!restore.save_stack())
				return {};
			ppu.gpr[1] = top - 0x100;
			ppu.fpr[1] = angle;
			constexpr u32 tangent_routine = 0x3a6e40;
			ppu.fast_call(tangent_routine, mem::toc);
			const auto tangent = static_cast<float>(ppu.fpr[1]);
			const bool completed = !::is_stopped(ppu.state.load());
			restore.restore();
			if (!completed || !restore.stack_restored || !std::isfinite(tangent) || tangent <= 0.0f)
				return {};
			return tangent;
		}
	} // namespace
	bool read_stage_projection(ppu_thread& ppu, u64 generation, stage_projection& out) noexcept
	{
		try
		{
			return vs_history_context(ppu, generation) && capture_projection(read_carry_word, out);
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_stage_projection(ppu_thread& ppu, u64 generation,
		const std::optional<stage_projection>& saved) noexcept
	{
		if (!saved)
			return true;
		try
		{
			return owner_ready(ppu, generation) && vs_history_context(ppu, generation) &&
			       restore_projection(saved, read_carry_word, [](std::uint32_t address, std::uint32_t bits)
				   {
					   be_t<u32> value = bits;
					   return vm::try_access(address, &value, sizeof(value), true);
				   });
		}
		catch (...)
		{
			return false;
		}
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
			const auto recovered = match_start_projection(carry, read_carry_word,
				[&](float angle) { return projection_tangent(ppu, angle); });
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
		try
		{
			if (!vs_history_context(ppu, generation))
				return false;
			const auto refusal = capture_background(read_carry_word, out);
			if (refusal != background_refusal::none)
			{
				// The table's count as the game holds it, so a refusal says whether the population or one slot failed.
				std::uint32_t count = ~0u;
				read_carry_word(replay_memory::background_count, count);
				pbd_carry_log.error("Background characters refused: %s (count %u, limit %u)", background_refusal_reason(refusal),
					count, replay_memory::background_limit);
			}
			return refusal == background_refusal::none;
		}
		catch (...)
		{
			return false;
		}
	}
	background_refusal apply_background_characters(ppu_thread& ppu, u64 generation,
		const std::optional<background_characters>& saved) noexcept
	{
		if (!saved)
			return background_refusal::none;
		try
		{
			if (!owner_ready(ppu, generation) || !vs_history_context(ppu, generation) ||
				((ppu.cia != mem::match_initialize || ppu.gpr[3] != 2) && !pbd::replay_native::can_initialize_round(ppu, generation)))
				return background_refusal::context;
			return restore_background(saved, read_carry_word, [](std::uint32_t address, std::uint32_t word)
				{
					be_t<u32> value = word;
					return vm::try_access(address, &value, sizeof(value), true);
				});
		}
		catch (...)
		{
			return background_refusal::access;
		}
	}
	bool read_effect_controller(ppu_thread& ppu, u64 generation, effect_controller& out) noexcept
	{
		try
		{
			effect_controller sample;
			if (!vs_history_context(ppu, generation) ||
				!vm::try_access(mem::effect_controller, sample.bytes.data(), mem::effect_controller_bytes, false))
				return false;
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	bool apply_effect_controller(ppu_thread& ppu, u64 generation, const effect_controller& saved) noexcept
	{
		try
		{
			if (!owner_ready(ppu, generation) || !vs_history_context(ppu, generation))
				return false;
			auto image = saved.bytes;
			if (!vm::try_access(mem::effect_controller, image.data(), mem::effect_controller_bytes, true))
				return false;
			effect_controller observed;
			return read_effect_controller(ppu, generation, observed) && observed == saved;
		}
		catch (...)
		{
			return false;
		}
	}
	bool read_actor_records(ppu_thread& ppu, u64 generation, actor_records& out) noexcept
	{
		try
		{
			actor_records sample;
			if (!actor_context(ppu, generation, {}) ||
				!vm::try_access(mem::actors, sample.bytes.data(), mem::actor_records_bytes, false))
				return false;
			out = sample;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
	namespace
	{
		// What this boot loaded for a side: its COM image's clip pairs and end, and the actor its bone-root object links
		// back to. An image without the COM header keeps an end of 0, which the plan refuses once placement has passed.
		loaded_side read_loaded_side(const actor_records& held, u32 side)
		{
			loaded_side out;
			const u32 base = placement_of(held, side).bank;
			std::array<be_t<u32>, 2 * mem::com_clip_pair_count> pairs{};
			if (word(base) == mem::com_version && word(base + 4) == mem::com_magic &&
				vm::try_access(base + mem::com_clip_pairs, pairs.data(), sizeof(pairs), false))
			{
				std::copy(pairs.begin(), pairs.end(), out.clip_pairs.begin());
				out.image_end = image_end(out.clip_pairs);
			}
			out.bone_root_actor = word(records_word(held, side, mem::actor_bone_root) + mem::bone_root_actor);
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
					side, base, word(base), word(base + 4), write.value, base + mem::com_payload_offset,
					base + replay_bank_offset::max_bank_span);
				return;
			case records_refusal::bone_root:
				pbd_carry_log.error("Side %u bone-root object 0x%08x names actor 0x%08x, not 0x%08x", side,
					records_word(held, side, mem::actor_bone_root), write.value, mem::actors + mem::actor_stride * side);
				return;
			default:
				pbd_carry_log.error("Side %u records word +0x%03x holds 0x%08x (%s); this boot loaded image 0x%08x..0x%08x, "
									"opposing 0x%08x..0x%08x",
					side, write.offset, write.value, refusal_reason(write.refusal), base, loaded[side].image_end, opposing,
					loaded[1 - side].image_end);
			}
		}
	} // namespace
	static records_refusal write_actor_records(ppu_thread& ppu, u64 generation, const actor_records& saved, u32& changed) noexcept
	{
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
			if (!vm::try_access(mem::actors, write.image.bytes.data(), mem::actor_records_bytes, true) ||
				!read_actor_records(ppu, generation, held) || held != write.image)
				return records_refusal::readback;
			changed = write.changed;
			return records_refusal::none;
		}
		catch (...)
		{
			return records_refusal::context;
		}
	}
	records_refusal apply_actor_records(ppu_thread& ppu, u64 generation, const actor_records& saved, u32& changed) noexcept
	{
		if (!owner_ready(ppu, generation) || ppu.cia != mem::match_initialize || ppu.gpr[3] != 2)
			return records_refusal::context;
		return write_actor_records(ppu, generation, saved, changed);
	}
	records_refusal apply_round_actor_records(ppu_thread& ppu, u64 generation, const actor_records& saved, u32& changed) noexcept
	{
		if (!owner_ready(ppu, generation) || !pbd::replay_native::can_initialize_round(ppu, generation))
			return records_refusal::context;
		return write_actor_records(ppu, generation, saved, changed);
	}
} // namespace pbd::replay_carry
