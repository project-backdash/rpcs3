#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_boot_request_state.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

LOG_CHANNEL(pbd_boot_log, "PBD boot");

namespace pbd::boot_request
{
	using namespace detail;
	namespace
	{
		// The size of the title movie's demuxer buffer. The thread's name tells it from another allocation of this size.
		constexpr u32 movie_buffer_bytes = 0x3700000;

		void boot_failed(detail::direct_boot* boot, const char* reason) noexcept
		{
			static std::atomic<bool> initialization_reported{false};
			const char* earlier = nullptr;
			const bool reported = boot ? !boot->failure.compare_exchange_strong(earlier, reason) : initialization_reported.exchange(true);
			if (!reported)
				pbd_boot_log.error("The boot stopped: %s.", reason);
		}
	} // namespace

	detail::direct_boot::direct_boot()
	{
		const auto wanted = pbd::configuration::current().utf8_path("PBD_BOOT_TARGET");
		// A replay's fresh boot always retires the title movie first: with the movie's buffer still held, the character select's
		// load is refused memory and the game reads into an unmapped page.
		media_retire = pbd::configuration::current().utf8_path("PBD_BOOT_MEDIA_RETIRE") == "1" ||
		               !pbd::configuration::current().utf8_path("PBD_REPLAY_V2_GAME").empty();
		enabled = !wanted.empty();
		if (wanted == "vs")
			target = boot_target::vs;
		else if (wanted == "practice")
			target = boot_target::practice;
		else if (!wanted.empty())
		{
			failure = "PBD_BOOT_TARGET names no mode";
			return;
		}
#ifdef PBD_DIAGNOSTIC_BUILD
		open_records(wanted);
#endif
	}

	// The title's menu is up and takes a mode request: no scene is running or asked for, its object is set up and the
	// saved options are in memory.
	bool detail::direct_boot::title_ready() const
	{
		// The title object's word that turns 1 once the object is set up.
		constexpr u32 object_set_up = 0x80;
		// The cursor's value on the PRESS START screen; the menu's items are 0 to 7.
		constexpr u32 press_start = 8;
		constexpr u32 settled_frames = 100;
		// The save every game starts from holds these.
		constexpr u32 agreed_difficulty = 1, agreed_round_time = 2;
		return word(game_address::scene_manager) == game_address::manager_on_title && word(game_address::scene_request) == game_address::no_mode_request &&
		       word(pbd::supported_game::scene_address) == pbd::supported_game::scene::none &&
		       word(pbd::supported_game::subscene_address) == pbd::supported_game::scene::nothing_pending &&
		       word(pbd::supported_game::game_mode_address) == 0 &&
		       title && word(title + object_set_up) == 1 && word(game_address::title_cursor) != press_start &&
		       word(game_address::scene_timer) >= settled_frames &&
		       byte(game_address::save_preferences) == agreed_difficulty && byte(game_address::save_round_time) == agreed_round_time;
	}

	// The title movie was told to stop and has given back its memory and ended its worker and its demuxer.
	bool detail::direct_boot::movie_retired() const
	{
		return teardown_requested && media_generation == teardown_media_generation &&
		       media_free_observed && media_exit_observed && media_allocations.empty() &&
		       word(game_address::movie_demuxer_state) == 0 && byte(game_address::movie_demuxer_joined) == 1;
	}

	// True when apply() has something to do at this boundary: stop the title movie, or request the mode.
	bool detail::direct_boot::observe_owner(ppu_thread& ppu, u32 address)
	{
		if (applied && !recording())
			return false;
		if (address == title_screen_entry)
			title = static_cast<u32>(ppu.gpr[3]);
		record_owner(ppu, address);
		if (address != pbd::supported_game::boundary_pc || pbd::guest_call::active())
			return false;
		constexpr u32 ready_boundaries = 20; // in a row
		stable = title_ready() ? stable + 1 : 0;
		const bool can_teardown = media_retire && !teardown_requested && media_generation && !media_allocations.empty();
		return target != boot_target::none && !attempted && stable >= ready_boundaries && !ppu.state.load() &&
		       (!media_retire || movie_retired() || can_teardown);
	}

	const char* failure() noexcept
	{
		try
		{
			if (const char* reason = state()->failure)
				return reason;
		}
		catch (...)
		{
			// The state could not be made.
		}
		return "the boot could not be set up";
	}

	void memory_allocated(cpu_thread& cpu, u32 address, u32 bytes) noexcept
	{
		if (bytes != movie_buffer_bytes)
			return;
		std::shared_ptr<detail::direct_boot> boot;
		try
		{
			boot = state();
			auto& s = *boot;
			if (!s.enabled || s.failure || cpu.get_name().find("CPamfDemuxer") == std::string::npos)
				return;
			std::lock_guard lock(s.mutex);
			s.media_allocations[address] = cpu.id;
			s.media_worker = cpu.id;
			++s.media_generation;
			s.media_free_observed = false;
			s.media_exit_observed = false;
			const u64 ms = s.elapsed();
			const u32 frame = word(pbd::supported_game::frame_counter);
			s.record([&]
				{
					return pbd::json::object_writer{}
				        .string("type", "media_allocated")
				        .integer("ms", ms)
				        .integer("frame", frame)
				        .integer("address", address)
				        .integer("bytes", bytes)
				        .integer("worker", cpu.id)
				        .integer("generation", s.media_generation)
				        .line();
				});
		}
		catch (...)
		{
			boot_failed(boot.get(), "an error while noting the title movie's memory");
		}
	}

	void memory_freed(cpu_thread& cpu, u32 address, u32 bytes) noexcept
	{
		if (bytes != movie_buffer_bytes)
			return;
		std::shared_ptr<detail::direct_boot> boot;
		try
		{
			boot = state();
			auto& s = *boot;
			if (!s.enabled || s.failure)
				return;
			std::lock_guard lock(s.mutex);
			const auto found = s.media_allocations.find(address);
			if (found == s.media_allocations.end())
				return;
			const u32 worker = found->second;
			s.media_allocations.erase(found);
			if (worker == s.media_worker)
				s.media_free_observed = true;
			const u64 ms = s.elapsed();
			const u32 frame = word(pbd::supported_game::frame_counter);
			s.record([&]
				{
					return pbd::json::object_writer{}
				        .string("type", "media_freed")
				        .integer("ms", ms)
				        .integer("frame", frame)
				        .integer("address", address)
				        .integer("bytes", bytes)
				        .integer("worker", worker)
				        .integer("freeing_thread", cpu.id)
				        .integer("generation", s.media_generation)
				        .line();
				});
		}
		catch (...)
		{
			boot_failed(boot.get(), "an error while noting the release of the title movie's memory");
		}
	}

	void thread_exited(ppu_thread& ppu) noexcept
	{
		std::shared_ptr<detail::direct_boot> boot;
		try
		{
			boot = state();
			auto& s = *boot;
			if (!s.enabled || s.failure)
				return;
			std::lock_guard lock(s.mutex);
			if (!s.media_worker || ppu.id != s.media_worker)
				return;
			s.media_exit_observed = true;
			const u64 ms = s.elapsed();
			const u32 frame = word(pbd::supported_game::frame_counter);
			s.record([&]
				{
					return pbd::json::object_writer{}
				        .string("type", "media_worker_exited")
				        .integer("ms", ms)
				        .integer("frame", frame)
				        .integer("worker", ppu.id)
				        .integer("generation", s.media_generation)
				        .integer("allocations_live", s.media_allocations.size())
				        .line();
				});
		}
		catch (...)
		{
			boot_failed(boot.get(), "an error while noting the end of the title movie's thread");
		}
	}

	bool event(ppu_thread& ppu, u32 address) noexcept
	{
		std::shared_ptr<detail::direct_boot> boot;
		try
		{
			boot = state();
			auto& s = *boot;
			if (!s.enabled)
				return true;
			if (s.failure)
				return false;
			bool request = false;
			{
				std::lock_guard lock(s.mutex);
				if (ppu.id == pbd::supported_game::main_ppu_id)
				{
					request = s.observe_owner(ppu, address);
				}
				s.record_draw(ppu, address);
			}
			if (request && !apply(ppu, s))
				return false;
			return !s.failure;
		}
		catch (...)
		{
			boot_failed(boot.get(), "an error in a step of the boot");
			return false;
		}
	}
} // namespace pbd::boot_request
