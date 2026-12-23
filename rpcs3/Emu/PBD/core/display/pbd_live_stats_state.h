#pragma once

// The netcode stats behind the connection line: relaxed atomics the owner thread writes and the RSX overlay reads. Each
// shown number is one atomic, so a torn read only mixes adjacent events for one refresh.
#include "Emu/PBD/core/util/pbd_env.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace pbd::live_stats
{
	// Text refresh period of the overlay: four refreshes a second.
	inline constexpr std::uint64_t refresh_interval_us = 250000;

	enum : std::uint32_t
	{
		mode_idle = 0,     // no session configured in this process (ordinary play)
		mode_straight = 1, // a session without rolling corrections or a peer (input script playback, single corrections)
		mode_rolling = 2,  // single-instance rolling corrections
		mode_peer = 3,     // two-peer fight from a start state
		mode_session = 4,  // netplay session (menus and matches) with a peer
		mode_practice = 5, // local Practice; the net line stays hidden but the shared leave prompt may show
	};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324) // The cache-line alignment and its tail padding are part of the published layout.
#endif
	struct alignas(64) block
	{
		std::atomic<std::uint32_t> generation{0}; // session configurations seen; 0 = no session in this process
		std::atomic<std::uint32_t> mode{mode_idle}, role{0}, session_tag{0};
		std::atomic<std::uint32_t> boundary{0};                  // next_index after the newest completed live row
		std::atomic<std::uint32_t> input_delay{0};               // D: configured or negotiated input delay (rolling: roll_delay)
		std::atomic<std::uint32_t> peer_delay{0}, next_delay{0}; // delay + 1, zero while unknown or unchanged
		std::atomic<std::uint32_t> peer_rollback{0};             // the other seat's recent deepest rollback + 1, zero while unreported
		std::atomic<std::uint32_t> delay_now{0};                 // delay of the newest assign row + 1 (0 = no assign row yet)
		std::atomic<std::uint32_t> max_prediction{0};            // prediction bound (PBD_PEER_MAX_PREDICTION)
		std::atomic<std::uint32_t> window{0};                    // rollback window (peer_delay; rolling: roll_delay)
		std::atomic<std::uint32_t> rtt_last_us{0}, rtt_avg_us{0}, rtt_jitter_us{0}, rtt_samples{0};
		std::atomic<std::int32_t> adv_milli{0}, error_milli{0};
		std::atomic<std::uint32_t> adv_valid{0};  // bit 0: advantage estimate valid; bit 1: halved-difference error valid
		std::atomic<std::uint32_t> predicting{0}; // ticks this boundary predicts (ahead0 of the hold loop)
		std::atomic<std::uint32_t> corrections{0}, depth_last{0}, depth_max{0};
		std::atomic<std::uint32_t> restore_last_us{0}, restore_avg_us{0}, restore_max_us{0};
		std::atomic<std::uint32_t> tick_last_us{0}, tick_avg_us{0}, tick_max_us{0}, ticks_replayed{0};
		std::atomic<std::uint32_t> correction_last_us{0}, correction_avg_us{0}, correction_max_us{0};
		std::atomic<std::uint32_t> hash_checks{0};
		std::atomic<std::int32_t> hash_tick{-1}, mismatch_tick{-1};
		// Whether the newest boundary is in a match, the largest recent rollback depth, and the share of lost first
		// datagrams.
		std::atomic<std::uint32_t> in_match{0}, depth_recent{0}, loss_permille{0};
		// A completed two-second window of live fight frames ran below 90% speed; cleared outside fighting.
		std::atomic<std::uint32_t> game_slow{0};
		// 1 when the session's datagrams go through the relay (PBD_PEER_ROUTE=relay): the connection line shows a Relay tag.
		std::atomic<std::uint32_t> relayed{0};
		// Leaving a session in game: 1 while this PC's player holds Select (the game never sees it in a session), and how long
		// Start + Select have been held together (the hold that ends the session), in milliseconds.
		std::atomic<std::uint32_t> leave_select{0}, leave_hold_ms{0};
		// Replay controls: playing state, speed step, controlled side, match number and frame.
		std::atomic<std::uint32_t> replay_state{0}, replay_speed{2}, replay_control{0}, replay_match{0}, replay_frame{0};
		// While a round is being fought: its number in the match and the frames since its "Fight!" (0 = between rounds).
		std::atomic<std::uint32_t> replay_round{0}, replay_round_frame{0};
		// Replay takeover: on, its state (0 watching, 1 armed, 2 in control, 3 end prompt, 4 enable prompt), the side,
		// the frames left and the prompt's choice (0 Try again/Yes, 1 Return to replay/No).
		std::atomic<std::uint32_t> takeover_on{0}, takeover_state{0}, takeover_port{0}, takeover_frames_left{0}, takeover_choice{0};
		// Local Practice dummy: 0 ready, 1 recording, 2 accept prompt, 3 playback, 4 settings. Slot is zero-based; interval is
		// 0 short, 1 normal, 2 slow, 3 shuffle. The emulator owns the recordings; this block carries display state only.
		std::atomic<std::uint32_t> practice_dummy_on{0}, practice_dummy_state{0}, practice_dummy_slot{0}, practice_dummy_frames{0};
		std::atomic<std::uint32_t> practice_dummy_choice{0}, practice_dummy_row{0}, practice_dummy_frequency{1}, practice_dummy_interval{1};
		std::atomic<std::uint32_t> practice_dummy_slots{0};
		std::atomic<const char*> end_reason{nullptr}; // reason_text literal once the session finished
		std::atomic<const char*> guard{nullptr};      // the failed guard's literal (fail())
	};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

	static_assert(std::atomic<std::uint32_t>::is_always_lock_free && std::atomic<std::int32_t>::is_always_lock_free &&
					  std::atomic<const char*>::is_always_lock_free,
		"the stats block must be lock-free");
	static_assert(alignof(block) == 64, "the stats block shares no cache line with the pacing atomics");

	inline block stats;

} // namespace pbd::live_stats
