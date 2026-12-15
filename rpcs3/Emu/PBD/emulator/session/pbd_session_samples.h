#pragma once

#include "Emu/PBD/core/rollback/pbd_checkpoint_write_plan.h"
#include "Emu/PBD/core/session/pbd_session_trace.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::session_runtime
{
	using session_clock = std::chrono::steady_clock;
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
		takeover_relaunch,
		lobby_set_ended
	};
	enum class replay_control_result : u8
	{
		go,
		stopped,
		restored
	};
	// Start state expectations, defaulting to the arcade start; another start state declares its own through the
	// PBD_FIXTURE_* values, and every check still fails closed.
	struct initial_state_expectations
	{
		u32 input_counter = 0x4e0;
		u32 battle_counter = 0x4e0;
		std::string player_sha256 = "8d3e9dab0b73143d6806e79bf81aa6307993a04cdf2e8f6a3ad8f5657d56d68e";
		std::vector<std::pair<u32, u32>> scenes{{17, 44}, {16, 44}};
		std::string source = "default_arcade";
	};
	inline initial_state_expectations& initial_state() noexcept
	{
		static initial_state_expectations value;
		return value;
	}
	inline constexpr u32 counter_address = game_address::input_counter;
	// The game's input ring: 16 big-endian words per port, port 1's 0x20 bytes after port 0's,
	// and the count of slots written, which the input thread advances after writing both ports' words.
	inline constexpr u32 input_ring_address = game_address::input_ring, input_ring_written_address = game_address::input_ring_written;
	inline constexpr u32 masks_address = game_address::input_masks;
	// Session buttons in the game's canonical 16-bit word (digital1 in the high byte).
	inline constexpr u16 session_select_bit = 0x0100, session_start_bit = 0x0800;
	// Start + Select held for this many accepted local samples (2 s at 60 per second) ends the session (filter_local_sample).
	inline constexpr u32 session_leave_hold_ticks = 120;
	// The VS loop passes scene 0 for one boundary between screens; the title screen and main menu stay in it. This many
	// consecutive scene-0 boundaries (5 s) means the game left VS mode.
	inline constexpr u32 session_left_vs_boundaries = 300;
	inline constexpr u64 frame_period_us = 16667; // one 60 Hz game frame
	inline constexpr u32 mapping_pointer = 0x468628;
	inline constexpr u32 mapping_base = game_address::controller_mappings;
	// Input load and return occur once per port between boundary entry and tick completion.
	inline constexpr std::array<u32, 6> stage_pcs{pbd::supported_game::boundary_pc, 0x12f80, 0x12ec0, 0x12f80, 0x12ec0, 0x12efc};
	struct session_error
	{
		const char* message;
	};

	struct port_sample
	{
		bool input_read_seen = false;
		bool injected = false;
		bool post_seen = false;
		bool stored_held_read = false;
		bool stored_rising_read = false;
		bool posted = false;
		u64 original_r3 = 0;
		u16 injected_r3 = 0;
		u64 raw = 0;
		u64 effective = 0;
		u64 held = 0;
		u64 rising = 0;
		u32 stored_held = 0;
		u32 stored_rising = 0;
	};

	struct update_sample
	{
		bool entry_seen = false;
		bool before_read = false;
		bool after_read = false;
		bool completed = false;
		u32 stage = 0;
		u32 last_pc = 0;
		u64 host_start_ns = 0;
		u64 host_end_ns = 0;
		u64 hook_duration_ns = 0;
		u32 before_counter = 0;
		u32 after_counter = 0;
		u64 entry_r1 = 0;
		std::array<u16, 2> raw{};
		pbd::session_start::phase start_phase{};
		const char* failure = nullptr;
		const char* soft = nullptr; // Round-transition mode: first recorded (non-fatal) guard of this dispatch.
		std::array<port_sample, 2> ports{};
		// The throw break rule's record of this tick per port: the input step, Practice's word before its delay and what
		// the word load used. Re-executions record again.
		std::array<pbd::throw_break::port_record, 2> throw_break{};
	};

	// One-tick frame counters: battle counters written only inside the battle update (the second is the consumer, the
	// third the round timer) and its pause flag.
	inline constexpr std::array<u32, 5> battle_counter_addresses{game_address::battle_counter, game_address::battle_consumer_counter, game_address::round_timer, game_address::round_call_counter, game_address::pause_flag};
	// Canonical combat state hashed at every tick boundary: player records, battle state, input history/masks.
	inline constexpr std::array<std::pair<u32, u32>, 3> combat_regions{{{replay_memory::actors, replay_memory::actor_records_bytes},
		{pbd::supported_game::game_mode_address, 0xc54}, {game_address::input_history, 0x80}}};
	// Region 0 leaves out each fighter's bone-root pointer, whose object two peers may hold at different
	// addresses (pbd_supported_game.h actor_bone_root). The raw bytes stay in the mismatch bundles.
	inline constexpr std::array<std::pair<u32, u32>, 2> combat_pointer_spans{
		{{replay_memory::actor_bone_root, replay_memory::actor_bone_root + 4},
			{replay_memory::actor_stride + replay_memory::actor_bone_root,
				replay_memory::actor_stride + replay_memory::actor_bone_root + 4}}};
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
		bool read = false;
		bool checked = false;
		bool one_tick = false;
		bool held = false;
		u64 hold_ns = 0;
		bool round_reset = false;   // Round-transition mode: this boundary re-anchored the consumer expectation.
		bool fight = false;         // Round lifecycle: this boundary was exactly one battle tick (battle-side consumer stepped).
		bool lockstep = false;      // This boundary ran in phase lockstep (no prediction, no correction).
		u32 fight_count = 0;        // Round lifecycle: battle ticks since the run start; witness[1] == fixture().battle_counter + fight_count.
		std::array<u32, 2> scene{}; // Scene selectors read at this boundary (17/44 is the in-battle pair).
		u32 frame_counter = 0;      // Game-flow frame counter at this boundary (the match / round reseed source).
		u32 session_segment = 0, gate_hold = 0;
		std::array<u32, 2> look_slots{};
		std::array<u32, 5> battle_counters{};
		bool combat_read = false;
		std::array<u64, 3> combat{}; // FNV-1a 64 of each combat_regions entry at this boundary (final execution), excluding audio spans.
		u64 audio_bookkeeping = 0;   // FNV-1a 64 of the excluded sound-engine spans of region 0 (reported, never enforced).
		bool hash_relaxed = false;   // Non-fight boundary under the round lifecycle: audio/intro spans and the TLS tail left out.
		// Diagnostic, read on the owner before tick index runs: the random generator state digest and the round
		// countdown.
		bool generator_read = false;
		u32 generator_base = 0, generator_seed = 0;
		u64 generator_digest = 0;
		bool countdown_read = false;
		u16 countdown = 0;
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
		// Diagnostic, snapshotted at this boundary: FNV-1a 64 over each of effect_candidate_regions. The combat hashes
		// cover the players, the battle state and the input masks only, so this is the only reading of effect state.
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
		u32 ring_calls = 0; // vm::try_read_stream calls for serial capture, or caller/helper shards for parallel capture.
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

	// Capture-only probe: liblv2 lightweight mutexes and the sys_mutex the main PPU
	// uses every tick. Observation only; nothing is restored.
	inline constexpr const auto& sampled_lwmutexes = game_address::lwmutexes;
	inline constexpr u32 sampled_mutex_id = 0x85006d00;

	// Round trip: spans inside the tick write set that other threads write are never restored: the input thread's two
	// port rings and its counter, and spans changed while the owner was held.
	inline constexpr const auto& roundtrip_exclusions = game_address::write_exclusions;

	struct owner_context
	{
		std::array<u64, 32> gpr{};
		std::array<f64, 32> fpr{};
		std::array<v128, 32> vr{};
		u32 cr = 0, vrsave = 0;
		u64 lr = 0, ctr = 0;
		std::array<u8, 4> xer{};
	};

	inline owner_context read_context(const ppu_thread& ppu) noexcept
	{
		owner_context c;
		std::memcpy(c.gpr.data(), ppu.gpr, sizeof(ppu.gpr));
		std::memcpy(c.fpr.data(), ppu.fpr, sizeof(ppu.fpr));
		std::memcpy(c.vr.data(), ppu.vr, sizeof(ppu.vr));
		c.cr = ppu.cr.pack();
		c.vrsave = ppu.vrsave;
		c.lr = ppu.lr;
		c.ctr = ppu.ctr;
		c.xer = {u8{ppu.xer.so}, u8{ppu.xer.ov}, u8{ppu.xer.ca}, ppu.xer.cnt};
		return c;
	}

	inline void write_context(ppu_thread& ppu, const owner_context& c) noexcept
	{
		std::memcpy(ppu.gpr, c.gpr.data(), sizeof(ppu.gpr));
		std::memcpy(ppu.fpr, c.fpr.data(), sizeof(ppu.fpr));
		std::memcpy(ppu.vr, c.vr.data(), sizeof(ppu.vr));
		ppu.cr.unpack(c.cr);
		ppu.vrsave = c.vrsave;
		ppu.lr = c.lr;
		ppu.ctr = c.ctr;
		ppu.xer.so = c.xer[0] != 0;
		ppu.xer.ov = c.xer[1] != 0;
		ppu.xer.ca = c.xer[2] != 0;
		ppu.xer.cnt = c.xer[3];
	}

	inline std::string context_differences(const owner_context& a, const owner_context& b)
	{
		std::string out;
		const auto add = [&](const std::string& name)
		{
			if (!out.empty())
				out += ',';
			out += '"' + name + '"';
		};
		for (u32 i = 0; i < 32; i++)
		{
			if (a.gpr[i] != b.gpr[i])
				add(fmt::format("gpr%u", i));
			if (std::memcmp(&a.fpr[i], &b.fpr[i], sizeof(f64)))
				add(fmt::format("fpr%u", i));
			if (std::memcmp(&a.vr[i], &b.vr[i], sizeof(v128)))
				add(fmt::format("vr%u", i));
		}
		if (a.cr != b.cr)
			add("cr");
		if (a.vrsave != b.vrsave)
			add("vrsave");
		if (a.lr != b.lr)
			add("lr");
		if (a.ctr != b.ctr)
			add("ctr");
		if (a.xer != b.xer)
			add("xer");
		return out;
	}

	// Checkpoint ring entry for one tick boundary.
	struct ring_entry
	{
		bool valid = false;
		u32 index = 0, counter = 0;
		u64 voice_checkpoint_token = 0;
		// The input counter expectation at this boundary travels with the checkpoint, so a restore before a phase
		// change keeps the old offset.
		s32 consumer_offset = 0;
		u32 last_fight_index = 0; // Restored with the checkpoint for phase lockstep decisions.
		std::vector<u8> pages;
		owner_context context{};
		std::array<u32, 2> previous_held{};
		// Owner timebase reads made while executing this tick (replayed on correction).
		std::vector<std::pair<u32, u64>> clock;
		// Pages outside the static write set first stored into by the main PPU during this tick, with their prior bytes.
		// Write-site diagnostics per undo page: ppu.cia (chained static handlers update it only at chain start, so approximate) and ppu.lr.
		std::vector<u32> undo_pages, undo_pcs, undo_lrs;
		std::vector<u32> skip_pages, skip_pcs; // First stored by library (PRX/LLE) code this tick: never undone (diagnostics).
		std::vector<u32> foreign_pages;        // Write-fault capture: first written this tick by a thread other than the owner.
		std::vector<u8> undo_bytes;
		bool undo_overflow = false;
	};

	// Host state sampled before replay round tracking at a first dispatch. Restoring this slot and redispatching the
	// boundary makes the session take the same host-side decisions it took the first time.
	struct takeover_host_slot
	{
		pbd_replay_cursor cursor{};
		s32 consumer_offset = 0;
		u32 last_fight_index = 0;
		std::array<u32, 2> previous_held{};
		u32 replay_round = 0, replay_round_start = 0;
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
		bool replay_start_clean = false;
		u32 session_leave_hold = 0, session_leave_next_source = 0;
		bool session_leave_start_held = false;
		usz takeover_rounds_size = 0;
	};

	struct practice_route_snapshot
	{
		bool controlled = false, getup = false;
		std::array<u32, 2> action{};
		std::array<u32, 2> written{10, 10};

		bool operator==(const practice_route_snapshot&) const = default;
	};

	struct takeover_anchor
	{
		std::shared_ptr<const pbd::practice::native::frame_state> frame_state;
		bool valid = false, overflow = false;
		practice_route_snapshot practice_route;
		u32 index = 0, match = 0, frame = 0, segment = 0;
		std::array<u32, 2> scene{};
		u32 battle_counter = 0;
		u64 battle_anchor = 0, fault_remaps = 0, lifecycle_syscalls = 0;
		std::pair<u32, u32> fn_counters{};
		// The pinned takeover boundary uses the ring's checkpoint type, so restore and resume consume it exactly as a
		// correction consumes a ring entry.
		ring_entry checkpoint{};
		takeover_host_slot host{};
		std::vector<u32> journal_pages;
		std::vector<u8> journal_bytes;
		std::unordered_map<u32, usz> journal_index;
	};

} // namespace pbd::session_runtime
