#pragma once

#include "Emu/PBD/emulator/session/pbd_boot_request.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/emulator/game/pbd_guest_call.h"
#include "Emu/PBD/emulator/rollback/pbd_owner_flags.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/Cell/PPUThread.h"
#include "Crypto/sha256.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include "Utilities/File.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <tuple>
#include <vector>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

extern atomic_t<bool> g_user_asked_for_screenshot;

namespace pbd::boot_request::detail
{
	// Private linkage and payload above the called routine's stack pointer; guard bytes kept at the low end.
	constexpr u32 scratch_bytes = 0x8000, linkage_bytes = 0x100;
	constexpr u64 basis = 0xcbf29ce484222325ull, prime = 0x100000001b3ull;
	u32 word(u32 address);
	u32 byte(u32 address);
	u32 halfword(u32 address);
	u32 movie_child();
	std::string digest(u32 address, u32 bytes);
	u64 mix(u64 hash, u32 value);
	using restore_scope = pbd::guest_call::restore_scope<scratch_bytes>;
	struct boot_observation
	{
		pbd::diagnostic_output output;
		std::mutex mutex;
		std::string target;
		std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
		u64 bytes = 0, draws = 0, unmatched = 0;
		std::atomic<bool> failed{false};
		bool enabled = false, attempted = false, applied = false, executing = false;
		bool screenshots = false, select_image = false, fight_image = false;
		bool draw_witness = true;
		bool media_retire = false, teardown_requested = false, replay = false, capped = false;
		u32 teardown_child = 0, teardown_handle_generation = 0, teardown_media_generation = 0;
		u32 select_wait_observations = 0;
		std::map<u32, u32> media_allocations; // guest address -> allocating worker ID
		u32 media_worker = 0, media_generation = 0;
		bool media_free_observed = false, media_exit_observed = false;
		u32 image_scene = ~0u, image_stable = 0;
		u32 image_phase = ~0u, phase_stable = 0;
		u32 title = 0, stable = 0, last_frame = ~0u;
		std::array<u32, 4> previous{~0u, ~0u, ~0u, ~0u};
		std::array<u32, 2> previous_phase{~0u, ~0u};
		struct call
		{
			u32 caller, key, frame;
			u64 sp;
		};
		struct fingerprint
		{
			u64 count = 0, hash = basis;
		};
		std::map<std::pair<u32, u32>, call> pending;
		std::map<std::tuple<u32, u32, u32, u32>, fingerprint> rolls;

		boot_observation()
		{
			const auto path = pbd::configuration::current().utf8_path("PBD_BOOT_WITNESS");
			target = pbd::configuration::current().utf8_path("PBD_BOOT_TARGET");
#ifdef PBD_DIAGNOSTIC_BUILD
			screenshots = pbd::configuration::current().utf8_path("PBD_BOOT_SCREENSHOTS") == "1";
#endif
			draw_witness = pbd::configuration::current().utf8_path("PBD_BOOT_WITNESS_DRAWS") != "0";
			// A replay's fresh boot always retires the title movie first: with the movie's buffer still held, the character select's
			// load is refused memory and the game reads into an unmapped page.
			replay = !pbd::configuration::current().utf8_path("PBD_REPLAY_V2_GAME").empty();
			media_retire = pbd::configuration::current().utf8_path("PBD_BOOT_MEDIA_RETIRE") == "1" || replay;
			enabled = !path.empty() || !target.empty();
			if (!enabled)
				return;
			if (!target.empty() && target != "vs" && target != "practice")
			{
				failed = true;
				return;
			}
			// A boot request still verifies retirement and owner preservation when no diagnostic file is requested.
			if (path.empty())
				return;
			output.open(path, fs::rewrite);
			if (!output)
			{
				capped = true;
				return;
			}
			write(fmt::format("{\"type\":\"identity\",\"schema\":\"pbd-native-boot-witness-v1\",\"target\":\"%s\",\"control\":%s,\"rng_inventory_exhaustive\":false,\"mt_globally_coherent\":false,\"max_bytes\":%u}\n",
				target, target.empty() ? "true" : "false", static_cast<u32>(pbd::diagnostics::configured_limits()[4] / 4)));
		}
		void write(const std::string& row)
		{
			if (!output || failed || capped)
				return;
			// A lost boot record is observational only: retirement and owner checks keep their own failure state.
			if (row.size() > 65536 || output.write(row.data(), row.size()) != row.size())
			{
				capped = true;
				output.close();
				return;
			}
			bytes += row.size();
		}
		u64 elapsed() const
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
		}
		void sample(ppu_thread& ppu, const char* phase)
		{
			if (!output)
				return;
			std::ostringstream row;
			row << "{\"type\":\"state\",\"phase\":\"" << phase << "\",\"ms\":" << elapsed()
				<< ",\"frame\":" << word(pbd::supported_game::frame_counter) << ",\"pad_frame\":" << word(game_address::pad_frame)
				<< ",\"scene_timer\":" << word(game_address::scene_timer) << ",\"manager\":" << word(game_address::scene_manager)
				<< ",\"pending\":" << word(game_address::scene_request) << ",\"scene\":" << word(pbd::supported_game::scene_address)
				<< ",\"subscene\":" << word(pbd::supported_game::subscene_address) << ",\"mode\":" << word(pbd::supported_game::game_mode_address)
				<< ",\"current_phase\":" << word(game_address::current_phase) << ",\"pending_phase\":" << word(game_address::pending_phase)
				<< ",\"native_round_ordinal\":" << word(game_address::round_ordinal)
				<< ",\"title_cursor\":" << word(game_address::title_cursor) << ",\"title_last\":" << byte(game_address::title_last_choice)
				<< ",\"title_object\":" << title << ",\"title_initialized\":" << (title ? word(title + 0x80) : ~0u)
				<< ",\"native_title_state\":" << (title ? word(title + 0x58) : ~0u)
				<< ",\"prefs\":[";
			for (u32 i = 0; i < 6; ++i)
			{
				if (i)
					row << ',';
				row << byte(game_address::save_preferences + i);
			}
			row << "],\"rounds_source\":" << byte(game_address::rounds_option) << ",\"humans\":" << word(game_address::human_mask)
				<< ",\"flow_rules\":[" << word(game_address::rule_flag) << ',' << word(game_address::game_rules) << ',' << word(game_address::round_time_index)
				<< ',' << word(game_address::rounds_to_win) << ',' << word(game_address::game_rules + 0xc) << ',' << word(game_address::pause_flag)
				<< "],\"characters\":[" << word(game_address::selected_rows[0]) << ',' << word(game_address::selected_rows[1])
				<< "],\"cursors\":[" << word(game_address::select_record(0)) << ',' << word(game_address::select_record(1))
				<< "],\"random_panels\":[" << word(game_address::select_record(0) + game_address::select_random_panel) << ',' << word(game_address::select_record(1) + game_address::select_random_panel)
				<< "],\"mokujin_style_table\":[";
			for (u32 i = 0; i < 18; ++i)
			{
				if (i)
					row << ',';
				row << byte(game_address::generated_styles + i);
			}
			row << "],\"native_styles\":[" << halfword(game_address::actor(0) + pbd::replay_memory::actor_style) << ',' << halfword(game_address::actor(1) + pbd::replay_memory::actor_style)
				<< "],\"native_species\":[" << halfword(game_address::actor(0) + pbd::replay_memory::actor_fighter) << ',' << halfword(game_address::actor(1) + pbd::replay_memory::actor_fighter)
				<< "],\"round_random_words\":[" << halfword(game_address::actor(0) + game_address::actor_round_random) << ',' << halfword(game_address::actor(1) + game_address::actor_round_random)
				<< "],\"native_replay_flag\":" << word(game_address::replay_mode_flag)
				<< ",\"availability\":[" << word(game_address::character_unlocks) << ',' << word(game_address::character_unlocks + 4)
				<< "],\"stage\":" << word(pbd::supported_game::stage_address) << ",\"health\":[" << word(game_address::actor(0) + game_address::actor_health) << ',' << word(game_address::actor(1) + game_address::actor_health)
				<< "],\"battle_timer\":" << word(game_address::round_timer) << ",\"flow_lcg\":[" << word(game_address::flow_random[0]) << ',' << word(game_address::flow_random[1])
				<< "],\"media_generation\":" << media_generation << ",\"media_worker\":" << media_worker
				<< ",\"media_allocations_live\":" << media_allocations.size()
				<< ",\"media_free_observed\":" << (media_free_observed ? "true" : "false")
				<< ",\"media_exit_observed\":" << (media_exit_observed ? "true" : "false")
				<< ",\"movie_child\":" << movie_child()
				<< ",\"movie_task_state\":" << (movie_child() ? word(movie_child() + 0x48) : ~0u)
				<< ",\"movie_stop_requested\":" << (movie_child() ? word(movie_child() + 0x64) : ~0u)
				<< ",\"teardown_requested\":" << (teardown_requested ? "true" : "false")
				<< ",\"demux_state\":" << word(game_address::movie_demuxer + 0x2ac)
				<< ",\"demux_joined\":" << byte(game_address::movie_demuxer + 0x2bc)
				<< ",\"libc_seed\":" << word(static_cast<u32>(ppu.gpr[13]) - 0x7000)
				<< ",\"libc_shuffle_sha256\":\"" << digest(static_cast<u32>(ppu.gpr[13]) + 0x9094, 136)
				<< "\",\"mt_index\":" << word(game_address::mt_index) << ",\"mt_table_sha256\":\"" << digest(game_address::mt_state, 2496)
				<< "\",\"draws\":" << draws << ",\"unmatched\":" << unmatched << ",\"rng_callers\":[";
			bool first = true;
			for (const auto& [key, value] : rolls)
			{
				if (!first)
					row << ',';
				first = false;
				const auto [thread, core, generator, caller] = key;
				row << '[' << thread << ',' << core << ',' << generator << ',' << caller << ',' << value.count << ',' << value.hash << ']';
			}
			row << "]}\n";
			write(row.str());
		}

		bool observe_owner(ppu_thread& ppu, u32 address);
		void observe_draw(ppu_thread& ppu, u32 address);
		bool finish_request(ppu_thread& ppu, bool teardown, u32 child, u32 callback);
	};

	boot_observation& state();
	bool apply(ppu_thread& ppu, boot_observation& s);
} // namespace pbd::boot_request::detail
