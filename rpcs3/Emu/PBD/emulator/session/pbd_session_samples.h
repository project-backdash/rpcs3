#pragma once

#include "Emu/PBD/core/session/pbd_session_start.h"
#include "Emu/PBD/core/replay/pbd_page_journal.h"
#include "util/v128.hpp"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/core/session/pbd_session_trace.h"
#include "Emu/PBD/core/practice/pbd_practice_guard.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::session_runtime
{
	// Every step of a session reads the game's words by this name.
	using pbd::guest_memory::read_word;
	using session_clock = std::chrono::steady_clock;
	// The session clock in microseconds, as the datagrams and the peer link's records carry it.
	u64 session_us(session_clock::time_point at = session_clock::now());
	// The values travel in the end message to the other peer (end message offset 20): new reasons are appended, never inserted.
	// lobby_set_ended (11): the lobby ended the set through the set channel (end_set), which blames neither player.
	enum finish_reason : u32
	{
		collecting,
		update_limit,
		guard_failed,
		setup_failed,
		emulation_stopped,
		hook_invalidated,
		output_failed,
		user_stopped,
		match_ended,
		left_vs_mode,
		takeover_relaunch, // not sent any more; it keeps its number
		lobby_set_ended
	};
	enum class replay_control_result : u8
	{
		go,
		stopped,
		restored
	};
	// Start state expectations, defaulting to the arcade start; another start state declares its own through the
	// PBD_FIXTURE_* values, and a value that cannot be read still fails its check.
	struct initial_state_expectations
	{
		u32 input_counter = 0x4e0;
		u32 battle_counter = 0x4e0;
		std::string player_sha256 = "8d3e9dab0b73143d6806e79bf81aa6307993a04cdf2e8f6a3ad8f5657d56d68e";
		std::vector<std::pair<u32, u32>> scenes{{pbd::supported_game::scene::round_play, pbd::supported_game::scene::nothing_pending},
			{pbd::supported_game::scene::round_load, pbd::supported_game::scene::nothing_pending}};
		std::string source = "default_arcade";
	};
	inline constexpr u32 counter_address = game_address::input_counter;
	inline constexpr u32 masks_address = game_address::input_masks;
	// Start + Select held for this many accepted local samples (2 s at 60 per second) ends the session (filter_local_sample).
	inline constexpr u32 session_leave_hold_ticks = 120;
	// The VS loop passes supported_game::scene::none for one boundary between screens; the title screen and main menu
	// stay in it. This many consecutive boundaries without a scene (5 s) means the game left VS mode.
	inline constexpr u32 session_left_vs_boundaries = 300;
	inline constexpr u64 frame_period_us = 16667; // one 60 Hz game frame
	inline constexpr u32 mapping_base = game_address::controller_mappings;
	// Input load and return occur once per port between boundary entry and tick completion.
	inline constexpr std::array<u32, 6> stage_pcs{pbd::supported_game::boundary_pc, pbd::supported_game::input_load, pbd::supported_game::input_return,
		pbd::supported_game::input_load, pbd::supported_game::input_return, pbd::supported_game::tick_complete};
	struct session_error
	{
		const char* message;
	};

	// The words in the game's registers once it has latched the injected input.
	struct latched_words
	{
		u64 raw = 0, effective = 0, held = 0, rising = 0;
		bool operator==(const latched_words&) const = default;
	};

	struct port_sample
	{
		// Each reading is empty until the update reaches it.
		std::optional<u64> original_r3;
		std::optional<u16> injected_r3;
		std::optional<latched_words> latched;
		std::optional<u32> stored_held, stored_rising;
		bool posted = false; // Every word read back as injected.
	};

	struct update_sample
	{
		bool entry_seen = false;
		bool before_read = false;
		bool counter_gap = false;       // Any missing input-counter read, including one between entry and completion.
		bool counter_restarted = false; // A reset inside this tick changes the working count, not what was read on entry.
		bool completed = false;
		bool trace_dropped = false; // Rewind only subtracts copies accepted by the writer.
		u32 stage = 0;
		u32 last_pc = 0;
		u64 host_start_ns = 0;
		u64 host_end_ns = 0;
		u64 hook_duration_ns = 0;
		u32 before_counter = 0;
		std::optional<u32> after_counter; // empty while unread
		u64 entry_r1 = 0;
		std::array<u16, 2> raw{};
		pbd::session_start::phase start_phase{};
		const char* failure = nullptr;
		const char* soft = nullptr; // Round-transition mode: first recorded (non-fatal) guard of this dispatch.
		std::array<port_sample, 2> ports{};
		// The throw break rule's record of this tick per port: the input step, Practice's word before its delay and what
		// the word load used. Re-executions record again.
		std::array<pbd::throw_break::port_record, 2> throw_break{};

		// Both the input check and recorded input stream count a late restart from zero.
		u32 effective_counter() const noexcept
		{
			return counter_restarted ? 0 : before_counter;
		}
	};

	// Five words of the game that show whether exactly one battle update ran between two boundaries. Only the battle update
	// writes the first four. The rows and the refusal codes call the five the witness of the tick.
	namespace battle_counter
	{
		inline constexpr u32 updates = 0;     // one more with every battle update
		inline constexpr u32 inputs_used = 1; // one more; a new match sets it back, while the input counter starts again at every phase
		inline constexpr u32 round_timer = 2; // one less
		inline constexpr u32 round_calls = 3; // one more
		inline constexpr u32 paused = 4;      // not zero in the pause menu
	} // namespace battle_counter
	inline constexpr std::array<u32, 5> battle_counter_addresses{game_address::battle_counter, game_address::battle_consumer_counter, game_address::round_timer,
		game_address::round_call_counter, game_address::pause_flag};
	// The combat state hashed at every tick boundary: player records, battle state, input history/masks.
	inline constexpr std::array<std::pair<u32, u32>, 3> combat_regions{{{replay_memory::actors, replay_memory::actor_records_bytes},
		{pbd::supported_game::game_mode_address, 0xc54}, {game_address::input_history, 0x80}}};
	// Region 0 leaves out each fighter's bone-root pointer, whose object two peers may hold at different
	// addresses (actor_field::bone_root). The raw bytes stay in the mismatch bundles.
	inline constexpr std::array<std::pair<u32, u32>, 2> combat_pointer_spans{
		{{actor_field::bone_root, actor_field::bone_root + 4},
			{replay_memory::actor_stride + actor_field::bone_root,
				replay_memory::actor_stride + actor_field::bone_root + 4}}};
	inline constexpr bool combat_pointer_excluded(u32 region, u32 offset) noexcept
	{
		if (region != 0)
			return false;
		for (const auto& [begin, end] : combat_pointer_spans)
			if (offset >= begin && offset < end)
				return true;
		return false;
	}
	// Two 64 KiB regions near the game's effects, hashed per boundary so a correction that keeps the combat state but
	// loses a visible effect can be told apart. Their layout is not known.
	inline constexpr const auto& effect_candidate_regions = game_address::effect_candidate_regions;

	struct tick_sample
	{
		bool read = false;                // This boundary has its record.
		bool counted = true;              // The battle's counters could be read here.
		std::optional<bool> one_tick;     // Whether one battle update ran since the last boundary; empty where that was not checked.
		bool round_reset = false;         // The game had set its input counter back at this boundary.
		bool fight = false;               // Round lifecycle: exactly one battle update ran since the last boundary.
		bool lockstep = false;            // This boundary ran in phase lockstep (no prediction, no correction).
		u32 fight_count = 0;              // Round lifecycle: battle updates since the run's start; start.battle_counter and this make inputs_used.
		std::array<u32, 2> scene{};       // Scene and subscene words read at this boundary (round_play with nothing pending is the in-battle pair).
		std::optional<u32> frame_counter; // Game-flow counter (the match / round reseed source). Zero is a valid reading.
		u32 session_segment = 0, gate_hold = 0;
		std::array<u32, 2> look_slots{};
		std::array<u32, battle_counter_addresses.size()> battle_counters{};
		bool combat_read = false;
		// FNV-1a 64 of each combat_regions entry at this boundary (final execution), with combat_pointer_spans as zeros.
		// The second also takes in the random generator at a match tick; the first is 0 where hash_relaxed is set.
		std::array<u64, 3> combat{};
		u64 audio_bookkeeping = 0; // Region 0's hash where combat[0] is 0 (reported, never enforced).
		bool hash_relaxed = false; // Non-fight boundary under the round lifecycle: region 0, with its sound and intro state, and the TLS tail left out.
		// Diagnostic, read on the owner before tick index runs: the random generator state digest and the round
		// countdown.
		bool generator_read = false;
		u32 generator_base = 0, generator_seed = 0;
		u64 generator_digest = 0;
		std::optional<u16> countdown;
		u64 battle_time = 0, battle_reads = 0; // Battle clock value for this tick and cumulative policy reads
		// Sampled at the boundary because trace rows are formatted later.
		u32 battle_clock_version = 0;
		u64 battle_frame_samples = 0;
		// Diagnostic, snapshotted at this boundary (state before tick index executes): the game's load monitor entry
		// and the frame-start timestamp.
		bool monitor_read = false;
		u32 monitor_state = 0, monitor_start = 0, monitor_end = 0, monitor_index = 0;
		// The 64-bit frame-start timebase. At an ordinary boundary t this equals anchor + (t + 1) * F / 60.
		u64 frame_start = 0;
		bool frame_start_adapted = false; // the correction adapter wrote this boundary's logical frame start
		// Diagnostic builds only: FNV-1a 64 over each of effect_candidate_regions at this boundary. The combat hashes cover the
		// players, the battle state and the input masks only, so this is the only reading of effect state.
		bool effect_read = false;
		std::array<u64, 2> effect{};
		// Per-page FNV-1a 64 over the same two regions (16 pages each), which says whether a remaining difference sits in a
		// page the rolling undo touched or in one it never saw.
		std::array<u64, 32> effect_pages{};
		bool ring_captured = false;
		u64 ring_capture_ns = 0;
		u64 ring_bytes = 0, rtt_us = 0;
		u32 rollback_depth = 0;
		// The parts of the per-tick checkpoint capture, so its cost in every live tick can be attributed.
		u64 ring_pages_ns = 0, ring_context_ns = 0;
		u32 ring_calls = 0; // The threads that copied its pages.
		u32 faults = 0;     // Write-fault capture: faults handled since the previous boundary (any thread) ...
		u64 fault_ns = 0;   // ... and the time spent inside the handler for them.
	};

	struct trace_snapshot
	{
		u32 index = 0;
		update_sample row{};
		tick_sample tick{};
		bool in_match = false;
	};
	using trace_buffer = pbd::session_trace::buffer<trace_snapshot>;

	// The main thread's registers at a boundary. The rest of its processor state is left out because the next tick does not
	// read what the last one left in it:
	// - fpscr: recompiled code keeps only the result of the latest float comparison there, no rounding or exception bits.
	// - sat: stays zero unless the emulator's "PPU Set Saturation Bit" option is on, which it is not by default.
	// - nj and jm_mask, the vector unit's denormal mode: a setting, not a result. A correction relies on the game not
	//   switching it during play.
	// - the reservation: belongs to a load and the conditional store right behind it. The boundary stands in the game's
	//   frame loop, never between the two.
	struct owner_context
	{
		std::array<u64, 32> gpr{};
		std::array<f64, 32> fpr{};
		std::array<v128, 32> vr{};
		u32 cr = 0, vrsave = 0;
		u64 lr = 0, ctr = 0;
		std::array<u8, 4> xer{};
	};

	owner_context read_context(const ppu_thread& ppu) noexcept;
	void write_context(ppu_thread& ppu, const owner_context& c) noexcept;
	std::string context_differences(const owner_context& a, const owner_context& b);

	// What this PC carries from one tick to the next beside guest memory. A checkpoint holds it, and a restore puts it back
	// together with the pages.
	struct tick_carry
	{
		// What the input counter differs by from start.input_counter + index. The game restarts the counter at phase changes.
		s32 consumer_offset = 0;
		bool consumer_unread = false; // Rebase on the next observation, including after a checkpoint restore.
		// Corrections are confined to fights plus `delay` boundaries after the last; elsewhere boundaries run lockstep,
		// because outside fights the render thread drives a shared frame object a restore would rewind.
		u32 last_fight_index = 0;
		// Each port's held buttons in the last tick, which decide the next one's presses.
		std::array<u32, 2> previous_held{};
	};

	// Checkpoint ring entry for one tick boundary.
	struct ring_entry
	{
		bool valid = false;
		u32 index = 0, counter = 0;
		u64 voice_checkpoint_token = 0;
		tick_carry carried;
		// start.battle_counter stays out, although a takeover's slot holds it. verify_phase() moves it only at a menu boundary,
		// and no correction goes back across one: boundaries run in lockstep from the input delay after a fight's last tick on,
		// long before the battle scene ends.
		// Should one do so after all, the check of the fight steps ends the run (tick_witness_fight_count).
		std::vector<u8> pages;
		owner_context context{};
		// Pages outside the static write set first stored into by the main PPU during this tick, with their prior bytes.
		// Write-site diagnostics per undo page: ppu.cia (chained static handlers update it only at chain start, so approximate) and ppu.lr.
		std::vector<u32> undo_pages, undo_pcs, undo_lrs;
		std::vector<u32> foreign_pages; // Write-fault capture: first written this tick by a thread other than the owner.
		std::vector<u8> undo_bytes;
		bool undo_overflow = false;
	};

	// Host state sampled before replay round tracking at a first dispatch. Restoring this slot and redispatching the
	// boundary makes the session take the same host-side decisions it took the first time. It holds more than a ring entry
	// because a takeover can go back across rounds.
	struct takeover_host_slot
	{
		pbd::replay_cursor cursor{};
		tick_carry carried;
		u32 replay_round = 0;
		bool replay_was_fighting = false, replay_taken = false;
		u32 replay_control_port = 0;
		u32 session_segment = 0, session_segment_index = 0, session_segment_scene = 0;
		u32 session_prev_segment_index = 0, session_prev_segment_scene = 0, session_prev_segment_counter = 0;
		u32 session_segment_counter = 0;
		std::array<u32, 2> session_last_scene{};
		bool session_last_scene_valid = false, session_in_match = false;
		u32 session_matches = 0, session_match_start = 0, session_scene0_since = ~0u, session_pending_end = 0;
		u32 battle_counter = 0;
		u16 replay_pad = 0, replay_pad_prev = 0;
		u32 session_leave_hold = 0, session_leave_next_source = 0;
		bool session_leave_start_held = false;
	};

	struct practice_route_snapshot
	{
		// Whether Practice's route drives the dummy, and if it does, whether it is getting the dummy up from a hit.
		enum class drive : u8
		{
			none,
			controlled,
			getup
		} driving = drive::none;
		std::array<u32, 2> action{};
		std::array<u32, 2> written{pbd::practice::dummy_action::controller, pbd::practice::dummy_action::controller};

		bool controlled() const noexcept
		{
			return driving != drive::none;
		}

		// A chosen action may equal our temporary controller value. A comparison at release cannot tell them apart.
		void action_committed(u32 chosen) noexcept
		{
			if (controlled())
				action.fill(chosen);
		}

		bool operator==(const practice_route_snapshot&) const = default;
	};

	// A takeover restore names its action for the record writer; practice_restart is the longest name.
	using rewind_action_name = std::array<char, sizeof("practice_restart")>;

	struct takeover_anchor
	{
		std::shared_ptr<const pbd::practice::native::frame_state> frame_state;
		practice_route_snapshot practice_route;
		u32 index = 0, match = 0, frame = 0, segment = 0;
		std::array<u32, 2> scene{};
		u32 battle_counter = 0;
		u64 battle_anchor = 0, fault_remaps = 0, lifecycle_syscalls = 0;
		std::pair<u32, u32> fn_counters{};
		// The pinned takeover boundary uses the ring's checkpoint type, so restore and resume consume it exactly as a
		// correction consumes a ring entry.
		ring_entry checkpoint{}; // Its valid flag says whether the anchor as a whole can be restored.
		takeover_host_slot host{};
		pbd::replay_checkpoint::page_journal journal;
	};
} // namespace pbd::session_runtime
