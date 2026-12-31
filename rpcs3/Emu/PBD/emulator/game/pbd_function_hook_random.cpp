#include "stdafx.h"
#include "pbd_function_hook_event.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/game/pbd_random_caller.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"

namespace pbd::fn_hook::detail
{
	namespace random_core = pbd::supported_game::random_core;

	random_state& random_runtime() noexcept
	{
		static random_state instance;
		return instance;
	}

	// The game constructs the wolf in memory that it does not clear, so the byte that asks for a movement would keep what
	// stood there before.
	static void initialize_wolf_motion(ppu_thread& ppu)
	{
		using namespace pbd::supported_game::wolf_motion;
		const u32 actor = static_cast<u32>(ppu.gpr[4]);
		const u32 controller = static_cast<u32>(ppu.gpr[3]);
		const bool constructing = ppu.gpr[2] == pbd::supported_game::toc && ppu.lr == caller && actor && actor <= 0xfffff72fu;
		if (!constructing || !pbd::supported_executable::running())
			return;
		if (word_or(pbd::supported_game::stage_address, ~0u) != stage || !pbd::guest_code::matches(code))
			return;
		const bool own_controller = vm::check_addr(actor + actor_controller, vm::page_readable, 4) &&
		                            static_cast<u64>(vm::read32(actor + actor_controller)) + controller_bias == controller;
		if (!own_controller || !vm::check_addr(actor + request, vm::page_writable, 1))
			return;
		// Only the stock request routine sets this byte afterward.
		vm::write8(actor + request, 0);
	}

	// The main thread's state of the C library's generator, which rand() draws from.
	struct libc_random
	{
		u32 seed_word, seeded_flag;

		explicit libc_random(const ppu_thread& ppu)
			: seed_word(static_cast<u32>(ppu.gpr[13]) - pbd::supported_game::random_tls::seed_before_r13),
			  seeded_flag(static_cast<u32>(ppu.gpr[13]) + pbd::supported_game::random_tls::flag_after_r13)
		{
		}
		bool writable() const noexcept
		{
			return vm::check_addr(seed_word, vm::page_writable, 4) && vm::check_addr(seeded_flag, vm::page_writable, 1);
		}
		// The next rand() fills the table from the seed because the flag is clear.
		void reseed(u32 seed) const
		{
			vm::write32(seed_word, seed);
			vm::write8(seeded_flag, 0);
		}
	};

	void random_event::inspect_mt()
	{
		if (address == random_core::twister && !replay)
		{
			// MT in fights (see random_state::mt_in_fight): owner thread, live pass, battle scene. The core is always reached through a wrapper,
			// so its caller's return address is the one the wrapper saved in ITS caller's frame (back chain + 0x10).
			const u32 scene = word_or(pbd::supported_game::scene_address, pbd::supported_game::scene::none);
			if (pbd::supported_game::battle_scene(scene))
			{
				const u32 sp = static_cast<u32>(ppu.gpr[1]);
				const u32 caller = pbd::random_caller::mt_caller(static_cast<u32>(ppu.lr), sp,
					[](u32 at, std::uint64_t& value)
					{
						if (!vm::check_addr(at, vm::page_readable, sizeof(value)))
							return false;
						value = vm::read64(at);
						return true;
					});
				pbd::try_optional([&]
					{
						if (c.mt_in_fight[caller]++ == 0)
							pbd_fn_log.error(
								"Mersenne Twister drawn in a fight (tick %u, caller 0x%x): its state differs between PCs by design", current_tick.load(), caller);
					});
			}
		}
	}

	// The mob, stage and match reseeds all run in the loads before a battle. A load runs in lockstep, where no input is
	// predicted, and every scene change starts a segment whose first boundary no correction goes behind, so no re-executed
	// frame should come to one. If one does, the reseed stays out, because the live pass has numbered it already, and this
	// game may go on with other draws than its opponent's.
	void random_event::leave_out_reseed(u32& count, const char* what)
	{
		if (!count++)
			pbd_fn_log.error("session reseed left out of a re-executed frame: %s, tick %u", what, current_tick.load());
	}

	void random_event::seed_mobs()
	{
		if (address == session_sites.stage_check_end && c.stage_sync && c.match_seed_set)
		{
			initialize_wolf_motion(ppu);
			// Mob batch sync (see random_state::epoch). Only outside the battle; an unreadable scene counts as the battle.
			const u32 scene = word_or(pbd::supported_game::scene_address, pbd::supported_game::scene::round_play);
			if (replay)
			{
				if (!pbd::supported_game::battle_scene(scene))
					leave_out_reseed(c.replayed_mob_seeds, "mob batch");
				return;
			}
			const u32 tick = current_tick.load();
			const libc_random generator(ppu);
			if (!pbd::supported_game::battle_scene(scene) && !running.controllers_incomplete)
				running.controllers_incomplete = stage_controllers.size() >= 4096 || !pbd::try_optional([&]
					{
						stage_controllers.push_back(static_cast<u32>(ppu.gpr[3]));
					});
			if (const u32 batch = !pbd::supported_game::battle_scene(scene) && generator.writable() ? c.epoch.mobs.open(tick) : 0u)
			{
				const u32 seed = pbd::stage_sync::mob_batch_seed(c.match_seed_base, c.epoch.match_seeds, batch);
				generator.reseed(seed);
				pbd_fn_log.warning("session stage sync: libc rand() reseeded to %u before mob batch %u at tick %u (scene %u)", seed, batch, tick, scene);
			}
		}
	}

	void random_event::seed_stage()
	{
		if (address == session_sites.stage_check_start && c.stage_sync && c.match_seed_set)
		{
			// Stage sync (see random_state::stage_sync). Only on the exit frame of the load before the battle.
			const u32 scene = word_or(pbd::supported_game::scene_address, pbd::supported_game::scene::none);
			if (scene != pbd::supported_game::scene::pre_battle_load)
				return;
			const libc_random generator(ppu);
			if (replay)
				leave_out_reseed(c.replayed_stage_seeds, "stage");
			else if (generator.writable())
			{
				const u32 seed = pbd::stage_sync::screen_seed(c.match_seed_base, c.epoch.match_seeds);
				generator.reseed(seed);
				pbd_fn_log.warning("session stage sync: libc rand() reseeded to %u at tick %u (match %u)", seed, current_tick.load(), c.epoch.match_seeds + 1);
			}
		}
	}

	void random_event::reseed_match()
	{
		if (address == session_sites.reseed)
		{
			// Match seed (see random_state::match_seed_set), at the stock match-start reseed; `kind` is the mode reseeding (VS 2, arcade 8).
			const u32 kind = static_cast<u32>(ppu.gpr[26]);
			const u32 before = word_or(pbd::supported_game::frame_counter, 0);
			u32 after = before;
			const bool match_start = c.match_seed_set && (kind == 2 || kind == 8);
			if (match_start && replay)
				leave_out_reseed(c.replayed_match_seeds, "match start");
			else if (match_start && vm::check_addr(pbd::supported_game::frame_counter, vm::page_writable, 4))
			{
				// Match n of the session. High bit set and 2^24 apart per match: always above any real counter (frames since power-on) and above
				// the previous match's counter, so the game's comparisons with cached frame numbers stay monotone. That holds for
				// 127 matches; the bits are used up then, and every later match starts from the value of the 127th again.
				after = 0x80000000u | ((c.match_seed_base & 0x00ffffffu) + (std::min<u32>(c.epoch.match_seeds, 126u) + 1u) * 0x01000000u);
				vm::write32(pbd::supported_game::frame_counter, after);
				c.epoch.match_seeds++;
				c.epoch.mobs.begin_match();
			}
			pbd_fn_log.warning("session reseed: kind %u, tick %u, replay %d, frame counter %u -> %u (match seeds %u)", kind, current_tick.load(),
				replay ? 1 : 0, before, after, c.epoch.match_seeds);
		}
	}
} // namespace pbd::fn_hook::detail
