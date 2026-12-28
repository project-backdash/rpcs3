#pragma once
#include "Emu/PBD/core/util/pbd_types.h"
#include <atomic>
#include <array>

// Catch-up pacing: a correction re-executes ticks within one host frame, so the vblank thread posts one extra vblank
// per credit, one credit per replayed tick. Scheduled vblanks are untouched; guest logic never changes.
namespace pbd::replay_pacing
{
	// Wakes the vblank thread's poll so a credit is served at once (defined by the renderer, RSXThread.cpp).
	void notify_vblank();

	// The largest shift of the scheduled vblank grid per scheduled vblank: too small to see or hear.
	inline constexpr s64 slew_step_us = 250;

	// One boot's pacing between the session (owner PPU), the vblank thread and the RSX thread. The renderer owns it, so
	// every boot starts from zero.
	struct channel
	{
		std::atomic<u32> armed{0};   // nonzero while a session with replay pacing is active: the vblank thread polls credits
		std::atomic<u32> credits{0}; // virtual vblanks still to post
		std::atomic<u64> granted{0}; // credits granted by the session
		std::atomic<u64> posted{0};  // virtual vblanks posted by the vblank thread

		// Nonzero while a corrected window is re-executed with draw skipping: the RSX thread flips the frames submitted
		// meanwhile without executing their draw calls, so the guest's flip wait ends at once.
		std::atomic<u32> skip_draws{0};
		std::atomic<u64> frames_skipped{0};

		// Time sync between peers: a pending shift of the vblank grid in microseconds, applied at most slew_step_us per
		// vblank.
		std::atomic<s64> slew_us{0};
		std::atomic<s64> slewed_us{0};
		// Scheduled (real) vblanks posted so far.
		std::atomic<u64> scheduled{0};
		// A new vblank rate to use from the next vblank on (0 = none pending). The vblank thread otherwise takes
		// video.vblank_rate only once per emulated second, so a replay's speed change sets both.
		std::atomic<u32> vblank_request{0};
		// The player's own vblank rate while the game runs at another one (0 = it runs at the player's); see pbd_host_pace.h.
		std::atomic<u32> player_vblank{0};
		// A faster replay must also exceed a display-rate frame cap. Zero keeps the player's configured limiter.
		std::atomic<u32> player_rate{0};

		// Exact withhold: the session publishes the FIFO PUT position at the restore and the depth, and the RSX thread
		// withholds that many frames from there.
		std::atomic<u32> exact{0};
		std::atomic<u64> frames_ended{0}; // frame ends the RSX thread has counted

		// A marker keeps one slot, its number % marker_slots, in every array below.
		static constexpr u32 marker_slots = 8;
		std::array<std::atomic<u64>, marker_slots> markers{}; // (depth << 32) | put position
		std::atomic<u32> marker_write{0};                     // markers published so far (the RSX thread keeps its own read count)
		std::atomic<u32> markers_missed{0};                   // dropped because the RSX thread never stood at the position
		// At a marker hit the RSX thread publishes, per slot: the pre-restore frames it ended after the restore,
		// the re-executed ticks the session had completed by then, the hit time and slot + 1 of the marker last hit.
		std::array<std::atomic<u32>, marker_slots> marker_hit_lag{};
		std::array<std::atomic<u32>, marker_slots> marker_hit_replayed{};
		std::array<std::atomic<u64>, marker_slots> marker_hit_ns{}; // steady_clock nanoseconds since epoch
		std::array<std::atomic<u32>, marker_slots> marker_hit_slot{};
		std::atomic<u32> replay_completed{0}; // re-executed ticks completed in the current window
		// 1 while the RSX thread waits in the frame-handshake acquire for a value the guest has not written yet: it has
		// consumed everything up to the end of the last present.
		std::atomic<u32> handshake_parked{0};
		std::atomic<u64> handshake_waits{0};
		// Frame-handshake acquires the renderer found already passed.
		std::atomic<u64> handshake_passed{0};
		// At-risk withhold: a live frame that ends while a pending restore's marker is set was drawn from memory the
		// restore overwrote, so it is withheld.
		std::atomic<u32> withhold_at_risk{0};
		std::atomic<u32> restores_started{0};
		std::atomic<u64> frames_withheld_at_risk{0};
		// Frames withheld after an expired marker to cover the rest of its restore's depth.
		std::atomic<u64> markers_expired_withheld{0};

		void grant() noexcept
		{
			credits.fetch_add(1, std::memory_order_acq_rel);
			granted.fetch_add(1, std::memory_order_relaxed);
		}
		// One virtual vblank served at once: a watcher's catch-up frame waits for nothing.
		void grant_now() noexcept
		{
			grant();
			notify_vblank();
		}
		// A watcher replays confirmed input and never corrects, so it has no frames to withhold; it takes the setting
		// for the watch and gives it back when the watch ends.
		u32 suspend_exact_withhold() noexcept
		{
			return exact.exchange(0, std::memory_order_acq_rel);
		}
		void resume_exact_withhold(u32 saved) noexcept
		{
			exact.store(saved, std::memory_order_release);
		}
	};

	// Whether a watcher's catch-up frame skips its draws: all under the cover; on screen one per live frame period, so
	// VSync never holds the catch-up to the display rate.
	struct watcher_draws
	{
		u64 next_us = 0; // when a catch-up on screen draws its next frame (0: at its next frame)

		bool skip(bool fast, bool covered, u64 now_us, u64 period_us) noexcept
		{
			if (!fast || covered)
			{
				next_us = 0;
				return fast;
			}
			if (next_us && now_us < next_us)
				return true;
			// Drawn frames keep the live frame grid; a frame a period or more late starts it again.
			next_us = ((next_us && now_us - next_us < period_us) ? next_us : now_us) + period_us;
			return false;
		}
	};
} // namespace pbd::replay_pacing
