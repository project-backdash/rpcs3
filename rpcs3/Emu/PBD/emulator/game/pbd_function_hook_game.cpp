#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/diagnostics/pbd_function_hook_experiments.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"

// One game of the process: the seed it is bound to, and the reset that lets the next one start as in a fresh process.
namespace pbd::fn_hook
{
	using namespace detail;

	pbd::stage_sync::epoch reseed_epoch() noexcept
	{
		return random_runtime().epoch;
	}

	// No tick has run, and no match of this game has taken a seed yet.
	static bool before_first_match(const random_state& random)
	{
		return !current_tick.load() && !current_pass.load() && !random.epoch.match_seeds && !random.epoch.mobs.count() && !random.direct_match_epoch_applied;
	}

	bool bind_match_seed(u32 seed) noexcept
	{
		auto& c = random_runtime();
		const bool other_seed = c.match_seed_set && c.match_seed_base != seed;
		if (!seed || other_seed || !before_first_match(c) || !stage_controllers.empty() || running.controllers_incomplete)
			return false;
		c.match_seed_base = seed;
		c.match_seed_set = true;
		return true;
	}

	bool reset_for_next_game() noexcept
	{
		try
		{
			// Keep process settings; the next set supplies its seed through bind_match_seed.
			auto& random = random_runtime();
			random_state fresh;
			fresh.stage_sync = random.stage_sync;
			random = std::move(fresh);
			{
				// A thread stopped inside a voice claim never released it.
				auto& voice = voice_runtime();
				std::lock_guard lock(voice.lease_mutex);
				static_cast<voice_leases&>(voice) = voice_leases{};
			}
			running = game_state{};
			recorded.probe.allow_next_report();
		}
		catch (...)
		{
			pbd_fn_log.error("Resetting the hooks for the next game failed: %s", pbd::current_exception_text());
			return false;
		}
		// A new lobby command must arm rank screens so a resident game starts with the same values as a fresh peer.
		pbd::rank_screens::arm({}, {0u, 0u});
		return true;
	}

	// The calling thread is the supported game's main thread, stopped at a tick boundary outside every firmware call.
	static bool main_thread_at_boundary(ppu_thread& ppu)
	{
		using namespace pbd::supported_game;
		return get_current_cpu_thread() == &ppu && ppu.id == main_ppu_id && ppu.cia == boundary_pc && ppu.gpr[2] == toc && !ppu.current_function &&
		       pbd::replay_carry::owner_ready(ppu, static_cast<u64>(Emu.GetEmulationIdentifier())) &&
		       pbd::supported_executable::running();
	}

	static bool character_select_shown()
	{
		using namespace pbd::supported_game;
		be_t<u32> scene_id{}, pending{};
		return pbd::guest_memory::access(scene_address, &scene_id, 4, false) && pbd::guest_memory::access(subscene_address, &pending, 4, false) &&
		       scene_id == scene::character_select && pending == scene::nothing_pending;
	}

	bool begin_direct_match_epoch(ppu_thread& ppu, u32 seed, u32 prior_matches) noexcept
	{
		auto& c = random_runtime();
		if (!seed || !pbd::direct_match::requested() || !before_first_match(c) || !main_thread_at_boundary(ppu) || !character_select_shown())
			return false;
		if (!c.match_seed_set && pbd::replay_standby::requested())
		{
			c.match_seed_set = true;
			c.match_seed_base = seed;
		}
		if (!c.match_seed_set || seed != c.match_seed_base)
			return false;
		c.epoch = pbd::stage_sync::epoch::replay(prior_matches);
		c.direct_match_epoch_applied = true;
		return true;
	}
} // namespace pbd::fn_hook
