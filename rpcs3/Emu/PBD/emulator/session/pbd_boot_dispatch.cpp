#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "pbd_boot_request_state.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"

#include <functional>

namespace pbd::boot_request::detail
{
	namespace
	{
		// The task a two-word handle names: its address, then the generation the task had when the handle was made. 0 once the
		// task is gone. The title's own handle helper also clears a handle that is no longer valid; reading does not.
		u32 task_of(u32 handle)
		{
			const u32 task = word(handle);
			return task && task != ~0u && word(task + title_task::generation) == word(handle + 4) ? task : 0;
		}
	} // namespace

	u32 movie_child()
	{
		const u32 manager = word(game_address::movie_manager_toc_slot);
		if (!manager || manager == ~0u)
			return 0;
		const u32 task = task_of(manager + title_task::manager_task);
		return task ? task_of(task + title_task::child) : 0;
	}

	std::shared_ptr<direct_boot> boot_instances::get(u64 current)
	{
		if (!instance || generation != current)
		{
			instance = std::make_shared<direct_boot>();
			generation = current;
		}
		return instance;
	}

	std::shared_ptr<direct_boot> state()
	{
		static std::mutex mutex;
		static boot_instances boots;
		std::lock_guard lock(mutex);
		return boots.get(static_cast<u64>(Emu.GetEmulationIdentifier()));
	}

	namespace
	{
		// The reason a step of the boot failed; null when it did its work.
		using refusal = const char*;

		// Calls a routine of the title whose code title_code_matches() has checked.
		refusal call_title(ppu_thread& ppu, direct_boot& s, u32 entry, const guest_call::arguments& given, const std::function<bool()>& prepare = {})
		{
			const auto called = guest_call::call(ppu, entry, given, prepare);
			std::lock_guard lock(s.mutex);
			const u64 ms = s.elapsed();
			const u32 frame = word(pbd::supported_game::frame_counter);
			s.record([&]
				{
					return pbd::json::object_writer{}
				        .string("type", "native_call_return")
				        .integer("ms", ms)
				        .integer("frame", frame)
				        .integer("entry", entry)
				        .integer("result", called.r3)
				        .string("refusal", called.done() ? "" : called.refusal)
				        .integer("cpu_state", static_cast<u32>(ppu.state.load()))
				        .line();
				});
			return called.refusal;
		}

		// Asks the title movie's task to stop and notes which one it was; movie_retired() sees it end.
		refusal stop_movie(ppu_thread& ppu, direct_boot& s, u32 child)
		{
			if (const refusal failed = call_title(ppu, s, movie_stop_routine, {child}))
				return failed;
			if (word(child + title_task::stop_requested) != 1)
				return "movie_stop_not_requested";
			std::lock_guard lock(s.mutex);
			s.teardown_child = child;
			s.teardown_handle_generation = word(child + title_task::generation);
			s.teardown_media_generation = s.media_generation;
			s.teardown_requested = true;
			const u64 ms = s.elapsed();
			const u32 frame = word(pbd::supported_game::frame_counter);
			s.record([&]
				{
					return pbd::json::object_writer{}
				        .string("type", "native_movie_teardown_requested")
				        .integer("ms", ms)
				        .integer("frame", frame)
				        .integer("child", child)
				        .integer("handle_generation", s.teardown_handle_generation)
				        .integer("media_generation", s.teardown_media_generation)
				        .integer("worker", s.media_worker)
				        .line();
				});
			s.sample(ppu, "teardown_after");
			return nullptr;
		}

		// Sets the rounds preference, then requests the chosen mode.
		refusal request_mode(ppu_thread& ppu, direct_boot& s, u32 rounds_item)
		{
			{
				std::lock_guard lock(s.mutex);
				s.sample(ppu, "request_before");
			}
			const u32 rounds = rounds_choice(s.target);
			if (const refusal failed = call_title(ppu, s, preference_routine, {rounds_item, rounds}))
				return failed;
			if (byte(game_address::save_rounds) != rounds)
				return "rounds_preference_not_set";
			// The routine reads the item and the pad that chose it, the first one, from memory.
			constexpr u32 first_pad = 0x01000000;
			const u32 record = guest_call::argument_block(ppu);
			const auto write_record = [&]
			{
				std::array<be_t<u32>, 2> payload{be_t<u32>{mode_item(s.target)}, be_t<u32>{first_pad}};
				return pbd::guest_memory::access(record, payload.data(), sizeof(payload), true);
			};
			if (const refusal failed = call_title(ppu, s, mode_request_routine, {record}, write_record))
				return failed;
			std::lock_guard lock(s.mutex);
			s.applied = true;
			const u64 ms = s.elapsed();
			s.record([&]
				{
					return pbd::json::object_writer{}
				        .string("type", "request_applied")
				        .integer("ms", ms)
				        .integer("item", mode_item(s.target))
				        .line();
				});
			s.sample(ppu, "request_after");
			return nullptr;
		}

		// Whether the options menu's rounds item, whose setter the preference routine calls, is set up.
		bool rounds_item_ready()
		{
			// An item holds its table, whose fourth word is the setter's descriptor (entry, table of contents), and the address
			// of its saved byte.
			constexpr u32 item = game_address::option_items;
			const u32 setter = word(word(item) + 12), entry = word(setter);
			return word(item + 8) == game_address::save_rounds && word(setter + 4) == pbd::supported_game::toc &&
			       entry >= 0x10000 && entry < 0x400000;
		}

		bool title_code_matches()
		{
			// The movie's stop routine is three instructions; the word after it is checked with them.
			return guest_code::body_matches(mode_request_routine, 0x3dc, "02244922c6128a1e233814c1af5d152e7b8bd77a6a46954bb1c6bc900dbf154e") &&
			       guest_code::body_matches(preference_routine, 0x90, "81a254db75cfc221b5b07db3a285f9a3ca27a7c64a7e459d3aa5f376719afc72") &&
			       guest_code::body_matches(rounds_callback, 0xc0, "a2bcf3b309c1cb20f40571c764e45258207b89cd91c993aed306bedbe31d7655") &&
			       guest_code::body_matches(movie_stop_routine, 16, "7b2c3fc1b92b7f00f1c37c374487e888ca642423c82a37db07633af921178c0c");
		}

		// Stops the title movie, or requests the mode when that is done or not asked for.
		refusal next_step(ppu_thread& ppu, direct_boot& s)
		{
			const bool teardown = s.media_retire && !s.teardown_requested;
			if (!teardown)
				s.attempted = true;
			if (!pbd::supported_executable::running() ||
				ppu.id != pbd::supported_game::main_ppu_id || ppu.gpr[2] != pbd::supported_game::toc || ppu.current_function)
				return "unsupported_or_unsafe_owner";
			const char* owner_refusal = "boot_owner_scheduler";
			if (!pbd::replay_native::service_owner(ppu, static_cast<u64>(Emu.GetEmulationIdentifier()), &owner_refusal))
				return owner_refusal;
			const pbd::replay_native::owner_guard owner(ppu);
			if (!title_code_matches())
				return "native_code_identity_mismatch";
			if (!rounds_item_ready())
				return "rounds_item_not_initialized";
			const u32 child = movie_child();
			if (teardown)
				return child ? stop_movie(ppu, s, child) : "movie_not_found";
			// The movie that was told to stop, not another one, has ended.
			if (s.media_retire)
			{
				std::lock_guard lock(s.mutex);
				if (!child || child != s.teardown_child || word(child + title_task::generation) != s.teardown_handle_generation || !s.movie_retired())
					return "movie_retirement_or_owner_handle_not_preserved";
			}
			return request_mode(ppu, s, game_address::option_items);
		}
	} // namespace

	bool apply(ppu_thread& ppu, direct_boot& s)
	{
		const refusal failed = next_step(ppu, s);
		if (!failed)
			return true;
		std::lock_guard lock(s.mutex);
		const u64 ms = s.elapsed();
		s.record([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "request_refused")
			        .integer("ms", ms)
			        .string("reason", failed)
			        .integer("cpuFlags", static_cast<u32>(ppu.state.load()))
			        .boolean("schedulerPreemption", ppu.ack_suspend)
			        .line();
			});
		s.failure = failed;
		return false;
	}
} // namespace pbd::boot_request::detail
