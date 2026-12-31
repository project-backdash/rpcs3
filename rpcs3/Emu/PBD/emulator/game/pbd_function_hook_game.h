#pragma once

#include <util/types.hpp>

#include <atomic>
#include <vector>

#if defined(PBD_DIAGNOSTIC_BUILD) && defined(PBD_TEST_STYLE_DELAY)
class ppu_thread;
#endif

namespace pbd::fn_hook
{
	// An atomic that takes a fresh one's value by assignment. That happens between two games, with every guest thread joined.
	template <typename T>
	struct per_game : std::atomic<T>
	{
		constexpr per_game(T value = {}) noexcept
			: std::atomic<T>(value)
		{
		}
		using std::atomic<T>::operator=;
		per_game& operator=(const per_game& fresh) noexcept
		{
			this->store(fresh.load());
			return *this;
		}
	};

	// What the probes and the session know about the running game. reset_for_next_game() assigns a fresh one, so a value
	// added here starts every game of the process alike.
	struct game_state
	{
		// The session publishes the boundary it is in and whether this is a re-execution, so events can be attributed.
		per_game<u32> current_tick;
		per_game<u32> current_pass; // 0 = live, 1 = re-executed
		// Session exit gate (session storage::session_exit_gate): the first tick + 1 at which the gated screen's last readiness test found its slot
		// ready (0 = not yet; the session resets it at the screen's first frame), and whether the session holds that test failing in this tick.
		per_game<u32> gate_ready_tick;
		per_game<u32> gate_hold;
#if defined(PBD_DIAGNOSTIC_BUILD) && defined(PBD_TEST_STYLE_DELAY)
		per_game<u32> style_read_owner;
		bool style_result = false, style_held = false;
#endif
		// The node whose state word is masked for the current readiness test (0 = none). Owner PPU thread only.
		u32 gate_node = 0;
		// Watcher resource readiness: 0 = ordinary guest, 1 = retain scene::mode_init, 2 = finish native loading for
		// scene::resource_load.
		per_game<u32> spectator_vs_init_gate;
		// Rematch's final resource predicate in scene::mode_init shares the peers' existing loading exit gate.
		per_game<bool> rematch_vs_init_gate;
		// Stage sync: the mob controllers initialised outside the battle since the last match start (each controller's
		// address, in creation order). Owner PPU thread only (the probes and the session both run on it); the session digests and clears it at match start.
		std::vector<u32> stage_controllers;
		bool controllers_incomplete = false;
		// The session segment the game is in; recordings and replays name their start by it.
		per_game<u32> current_segment;
		// Guest sys_ppu_thread_detach attempts, including failed calls. Caller and target identify the thread
		// lifetime being changed; this count alone does not establish a voice fault or a session termination.
		per_game<u32> thread_detaches;
	};
	inline game_state running;
#if defined(PBD_DIAGNOSTIC_BUILD) && defined(PBD_TEST_STYLE_DELAY)
	void delay_style_read(ppu_thread& reader);
#endif

	// The names the session, the replays and the spectators read and write them by.
	inline constexpr auto& current_tick = running.current_tick;
	inline constexpr auto& current_pass = running.current_pass;
	inline constexpr auto& gate_ready_tick = running.gate_ready_tick;
	inline constexpr auto& gate_hold = running.gate_hold;
	inline constexpr auto& spectator_vs_init_gate = running.spectator_vs_init_gate;
	inline constexpr auto& rematch_vs_init_gate = running.rematch_vs_init_gate;
	inline constexpr auto& stage_controllers = running.stage_controllers;
	inline constexpr auto& current_segment = running.current_segment;
	inline constexpr auto& thread_detaches = running.thread_detaches;
} // namespace pbd::fn_hook
