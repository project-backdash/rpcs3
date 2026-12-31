#pragma once

#include "Emu/PBD/emulator/diagnostics/pbd_function_hook_experiments.h"
#include "pbd_function_hook_state.h"
#include "Emu/Cell/PPUThread.h"

#include <optional>

namespace pbd::fn_hook::detail
{
	struct random_event
	{
		random_state& c;
		ppu_thread& ppu;
		u32 address;
		bool replay;

		void inspect_mt();   // random_core::twister
		void seed_mobs();    // session_sites.stage_check_end
		void seed_stage();   // session_sites.stage_check_start
		void reseed_match(); // session_sites.reseed
		void leave_out_reseed(u32& count, const char* what);
	};

	struct hook_event
	{
		config& c;
		ppu_thread& ppu;
		u32 address;
		bool replay = false, skip = false, can_skip = false;

		hook_action run();

		// The handlers in the order run() calls them, with the address each acts at. config::configure_observed_sites and
		// configure_skippable put the same names into the probe lists. The sites of display_shape and of loader_observation
		// have no handler here: event() answers the first alone and reads the second before it calls run().
		std::optional<hook_action> admit();        // the four steps below, for every guest thread
		std::optional<hook_action> setup_save();   // supported_game::boundary_pc
		bool frame_boundaries();                   // supported_game::boundary_pc
		void observe_screens();                    // practice::native::frame_site, rank_screens::after_*
		std::optional<hook_action> enter_replay(); // replay_memory::match_initialize, style_producer, resource_handoff; a boot request's own
		void trace_render();                       // game_code::set_flip, flip_tail, present_end
		// voice_actions: game_code::voice_probes, for every guest thread
		// Every address; ends the event for all but the main thread. Then game_lifecycle::reset_phase and wall_phase,
		// custom_editor::profile_draws and select_rank_update, and the draws that practice::paint names.
		std::optional<hook_action> owner_entry();
		// throw_break::input_hook_sites and supported_game::gpu_load_probe go to the rollback session
		void player_draw_gate();                       // session_sites.player_draw
		void camera_gate();                            // session_sites.stage_camera_draw
		void fight_gate();                             // the replay policy's fight_skips
		std::optional<hook_action> character_policy(); // character_rule::availability_check, saved_fighter_reader
		std::optional<hook_action> vs_gate();          // game_code::readiness_test
		std::optional<hook_action> style_gate();       // game_address::style_ready_test
		// random_event's handlers stand among these. The steps of hook_experiments do too, which do nothing in a player build.
		void session_exit_gate(); // session_sites.slot_step_start, second_slot_step_start
		void clear_exit_gate();   // session_sites.slot_step_end, second_slot_step_end
		void early_flush();       // game_code::flip_tail

		// Ends the event and the thread with it.
		hook_action refuse() noexcept;
	};
} // namespace pbd::fn_hook::detail
