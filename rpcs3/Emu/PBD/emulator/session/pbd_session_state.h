#pragma once

#include "Emu/PBD/core/peer/pbd_peer_announcements.h"
#include "Emu/PBD/core/peer/pbd_auto_delay.h"
#include "Emu/PBD/core/session/pbd_exit_gate_rule.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/emulator/rollback/pbd_combat_history.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"

#include <array>
#include <atomic>

namespace pbd::session_runtime
{
	using pbd::peer_announcements::announced_word;
	using pbd::peer_announcements::peer_ring;
	// The other peer's segment as its datagrams announce it: the first index, scene and frame counter, the rank stakes and
	// PLAYER DATA numbers it would write at the barrier, and its look slot.
	struct announced_segment
	{
		u32 number = 0, index = 0, scene = 0, counter = 0, rank_stakes = 0, records = 0, look_slot = 0;
		u32 delay_offer = 0;
	};
	// Session mode: menus and matches in one index space, segments, start policy and leaving.
	struct session_state
	{
		// Menus use lockstep in the session's shared index space; leaving battle ends only the match.
		// See docs/design/netcode-segment-barrier.md.
		bool enabled = false;
		bool in_match = false;
		// Session input policy.
		bool mask_start = false, failstop = false;
		u64 start_masked = 0, start_in_battle_executed = 0;
		// Start reaches only native intro and win-screen dispatches; a withheld press stays withheld until release.
		bool start_skip = false;
		u64 start_fight_masked = 0, start_passed = 0;
		std::atomic<bool> end_sent{false};
		// The leave chord's consecutive accepted samples and the next index that may count, so a sample is never
		// counted twice.
		u32 leave_hold = 0, leave_next_source = 0;
		bool leave_start_held = false; // Start stays removed after the combination until it is released
		u64 selects_masked = 0;
		// An end asked for between rows (the leave hold, leaving VS mode), taken at the next completed row like the stop file.
		u32 pending_end = 0; // finish_reason; collecting = none
		// First boundary of the current run of boundaries without a scene (session_left_vs_boundaries), ~0u outside one.
		u32 scene0_since = ~0u;
		u32 matches = 0, match_start = 0;
		u32 menu_hash_mask = 0; // PBD_SESSION_MENU_HASH: combat regions (bit k = region k) enforced on MENU ticks; match ticks: all three
		u32 seed = 0;
		bool seed_set = false;
		u32 generator_syncs = 0;
		bool start_synced = false; // the session's first frame: counter and generator set from the session seed (segment_agreement::start_sync)
		// Set both random-panel words from the session seed before character selection advances.
		// See docs/design/netcode-segment-barrier.md.
		u32 random_panel_syncs = 0;
		pbd::session_runtime::combat_history combat_history;
		// Segments: the barrier's scenes, indices and counters, this PC's and the other's.
		struct segments_state
		{
			// Align a new segment at the larger announced index before either peer executes it.
			// See docs/design/netcode-segment-barrier.md.
			u32 number = 0, index = 0, scene = 0;
			std::array<u32, 2> last_scene{};
			bool last_scene_valid = false;
			u32 peer_newest = 0;                 // newest segment the other peer has announced
			peer_ring<announced_segment> peer{}; // the current and previous segment of each of its datagrams
			u32 prev_index = 0, prev_scene = 0;
			// Keep the frame counter monotone on both peers and reseed the generator on menu entry.
			// See docs/design/netcode-segment-barrier.md.
			u32 counter = 0, prev_counter = 0;
			// Local stakes at the current/previous segment start. Commands plan only from matching words at the same
			// barrier, since the launchers can deliver their stakes at different times.
			u32 rank_stakes = 0, prev_rank_stakes = 0;
			// The same for the PLAYER DATA numbers each PC would write at the barrier: the bars
			// change only to numbers both announced.
			u32 records = 0, prev_records = 0;
			u32 look_slot = 0, prev_look_slot = 0;
			pbd::set_delay::offer delay_offer, prev_delay_offer;
		} segments;
		// The exit gate of the pre-battle screens and of the rounds' result screens.
		struct gate_state
		{
			// Hold the final readiness check until both peers can leave the loading screen together.
			// See docs/design/netcode-session-digests.md.
			bool enabled = false;
			u32 lag = 8, seg = 0, ready = 0; // gated segment, first ready index + 1 (0 = not yet)
			u32 through = 0;                 // readiness tests of every index below this value are recorded (sent to the other peer)
			bool opened = false;
			// Since when this PC, ready, has held the screen for the other one: the bound on that hold. Host time, never
			// sent, saved or read by the game.
			bool waiting = false;
			session_clock::time_point waiting_from{};
			u64 waiting_credit = 0;
			pbd::session_wait::input_stall stall{}; // the waits at this gate as the player sees them, on this PC only
			// The other peer's latest ready index + 1 by gated segment, and its recorded-through index by its current segment.
			peer_ring<announced_word> peer_ready{}, peer_through{};
			// The gated segment is a battle, whose rounds' result screens `round` follows.
			bool rounds = false;
			pbd::exit_gate_rule::round_exit round{};

			// Nothing of segment `number` has been tested yet.
			void arm(u32 number, bool battle) noexcept
			{
				seg = number;
				ready = 0;
				opened = waiting = false;
				rounds = battle;
				round.restart();
			}
			// The other peer's ready index + 1 for the screen held now, 0 while it has announced none.
			u32 peer_ready_at(u32 number) const noexcept
			{
				return pbd::exit_gate_rule::ready_for(peer_ready, number, rounds ? round.from() : 0u);
			}
		} gate;
		pbd::peer_announcements::session_digests digests;
	};
} // namespace pbd::session_runtime
