#pragma once

// The rest of one boundary once its tick index and row are known: handle() runs the boundary's stages; fail() ends the
// run at a guard and soft_fail() records a round-transition guard and goes on.

#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_call.h"

namespace pbd::session_runtime
{
	// The tick's words on their way into the game: its input counter is checked, each port gets its word where the game reads
	// the controller, and what the game made of the word is compared.
	struct tick_input : tick_call
	{
		const u32 pc;
		const replay_playback& playback;
		practice_state& practice;
		spectator_state& spectator;

		// True when the run ended at a guard.
		bool read_input_counter(bool soft_mode);
		bool inject_input(u32 port, port_sample& sample, u32 raw);
		bool verify_input(u32 port, port_sample& sample, u32 raw);
		void read_practice_input(u32 port, const port_sample& sample, u32& raw);
	};

	struct tick_dispatch : boundary
	{
		const u32 index;
		update_sample& row;
		tick_dispatch(boundary call, u32 tick, update_sample& sample) : boundary(call), index(tick), row(sample) {}

		tick_call this_tick() noexcept
		{
			return {engine, match, ppu, index, row};
		}
		void fail(const char* message)
		{
			this_tick().fail(message);
		}
		void soft_fail(const char* message)
		{
			this_tick().soft_fail(message);
		}
		void handle(bool soft_mode);
		void commit_spectator();

		// handle()'s parts, in the order they run: the entry stage and its steps, then the input stages.
		void entry_stage(bool soft_mode);
		bool prepare_battle_clock();
		bool adapt_frame_clock();
		bool read_boundary_input(bool soft_mode, bool& round_reset);
		bool verify_boundary_scene(bool scene_read, const std::array<be_t<u32>, 2>& scene_now, bool soft_mode);
		bool advance_native_match();
		bool verify_direct_replay();
		bool verify_spectator_replay();
		bool tick_record(bool round_reset, const std::array<be_t<u32>, 2>& scene_now, bool soft_mode);
		void begin_throw_break_tick();
		bool correction();
		bool peer_boundary(bool& roll_trigger);
		void input_stages(bool soft_mode);
	};
} // namespace pbd::session_runtime
