#pragma once

#include <memory>

#include "Emu/PBD/emulator/session/pbd_boot_request.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/emulator/game/pbd_guest_call.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::boot_request::detail
{
	using pbd::guest_memory::byte;
	using pbd::guest_memory::halfword;
	using pbd::guest_memory::word;

	// Words of the title's tasks, by offset: where one holds its generation, its state and, for the movie, that it was
	// asked to stop, and the handles by which the movie's manager and that manager's task hold the next one.
	namespace title_task
	{
		constexpr u32 generation = 12, state = 0x48, stop_requested = 0x64;
		constexpr u32 manager_task = 0xfc, child = 0x60;
	} // namespace title_task
	// The task that plays the title movie; 0 when there is none.
	u32 movie_child();

	// The mode PBD_BOOT_TARGET asks for.
	enum class boot_target
	{
		none, // only a diagnostic build's records were asked for: the title is watched and left to the player
		vs,
		practice,
	};
	// The number of the target's item in the title's mode request, and the value the rounds preference is set to first.
	constexpr u32 mode_item(boot_target target) noexcept
	{
		return target == boot_target::vs ? 2 : 5;
	}
	constexpr u32 rounds_choice(boot_target target) noexcept
	{
		return target == boot_target::vs ? 2 : 1;
	}

	// Takes the title straight to the requested mode: watches for the moment it is ready, has the title movie stopped and
	// its memory given back, then calls the title's own mode request (apply).
	struct direct_boot
	{
		std::mutex mutex;
		boot_target target = boot_target::none;
		std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
		std::atomic<const char*> failure{nullptr}; // the reason, once the boot has failed
		bool enabled = false, attempted = false, applied = false;
		bool media_retire = false, teardown_requested = false;
		u32 teardown_child = 0, teardown_handle_generation = 0, teardown_media_generation = 0;
		std::map<u32, u32> media_allocations; // guest address -> allocating worker ID
		u32 media_worker = 0, media_generation = 0;
		bool media_free_observed = false, media_exit_observed = false;
		u32 title = 0;  // the title screen's object
		u32 stable = 0; // boundaries in a row at which the title was ready

		direct_boot();
		u64 elapsed() const
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
		}

		bool title_ready() const;
		bool movie_retired() const;
		bool observe_owner(ppu_thread& ppu, u32 address);

		// Writes a row of the boot's records; `row` makes it and is called only while they are kept.
		template <typename Row>
		void record([[maybe_unused]] Row row)
		{
#ifdef PBD_DIAGNOSTIC_BUILD
			if (output)
				write(row());
#endif
		}
#ifdef PBD_DIAGNOSTIC_BUILD
		// The records of a boot (pbd_boot_records.cpp): rows about the title, the mode's start and its random draws in the
		// file PBD_BOOT_WITNESS names. They only read the game.
		pbd::diagnostic_output output;
		bool capped = false; // no further rows: the file would not open or took no more
		bool record_draws = true;
		u32 last_frame = ~0u, select_wait_observations = 0;
		std::array<u32, 4> previous{~0u, ~0u, ~0u, ~0u};
		std::array<u32, 2> previous_phase{~0u, ~0u};
		struct call
		{
			u32 caller, key, frame;
			u64 sp;
		};
		struct fingerprint
		{
			u64 count = 0;
			pbd::fnv1a64 hash;
		};
		std::map<std::pair<u32, u32>, call> pending;
		std::map<std::tuple<u32, u32, u32, u32>, fingerprint> rolls;
		u64 draws = 0, unmatched = 0;

		void open_records(const std::string& wanted);
		void write(const std::string& row);
		void sample(ppu_thread& ppu, const char* phase);
		void record_owner(ppu_thread& ppu, u32 address);
		void record_boundary(ppu_thread& ppu);
		void record_draw(ppu_thread& ppu, u32 address);
		bool recording() const
		{
			return bool(output);
		}
#else
		// A player build keeps no records.
		void sample(ppu_thread&, const char*)
		{
		}
		void record_owner(ppu_thread&, u32)
		{
		}
		void record_draw(ppu_thread&, u32)
		{
		}
		static constexpr bool recording()
		{
			return false;
		}
#endif
	};

	// In-flight movie callbacks retain the request they started with.
	struct boot_instances
	{
		std::shared_ptr<direct_boot> instance;
		u64 generation = 0;
		std::shared_ptr<direct_boot> get(u64 current);
	};
	std::shared_ptr<direct_boot> state();
	// Stops the title movie or requests the mode, whichever is next. False when the boot has failed.
	bool apply(ppu_thread& ppu, direct_boot& s);
} // namespace pbd::boot_request::detail
