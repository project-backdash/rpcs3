#pragma once

#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/core/rollback/pbd_frame_tags.h"

#include <atomic>
#include <array>
#include <string>
#include <map>

namespace pbd::frame_presentation
{
	// Labels published by the main PPU, never a read of live guest RAM from RSX.
	// They are temporal annotations, not a proof of which update built an image.
	inline std::atomic<u32> input_counter{0};
	void mark_input(u32 counter) noexcept;
	// An opt-in selector may key a real presented source by the live session's segment/counter.
	// This remains a temporal label: two repeatable straight captures are still required.
	inline std::atomic<u64> logical_context{~u64{0}};
	inline std::atomic<u32> logical_boundary{~u32{0}};
	inline frame_tag_queue frame_tags;
	bool queue_tags_enabled() noexcept;

	// The owner publishes one token template per boundary; the flip thunk copies it into a command record that the RSX
	// binds by address.
	class render_token_source
	{
		std::mutex mutex;
		frame_tag_queue::record current{};
		std::array<u32, 8> buffer_generations{};
		u64 epoch = 0, render_serial = 0, request_serial = 0;
		u32 replay_generation = 0, flips_since_boundary = 0;
		u32 current_segment = ~u32{0}, segment_start = 0;
		u32 first_callback = 0;
		bool have_boundary = false, previous_live = true;

	public:
		void boundary(u32 counter, u32 segment, bool live, u32 represented_tick, u64 session_epoch, u32 scene = ~u32{0}) noexcept;
		// Called on the thread that entered the flip thunk. Only the session's owner carries a live identity; other
		// callers are registered so pairing stays exact, but never selected.
		frame_tag_queue::record register_flip(u32 caller_thread, bool owner, u32 buffer, u32 entry_current, u32 begin, u32 end, u32 context,
			u32 callback = 0) noexcept;
	};
	inline render_token_source render_tokens;
	void mark_logical(u32 counter, u32 segment, bool live, u32 boundary, u32 scene = ~u32{0}) noexcept;

	// Trace-only queue provenance. The environment value is an absolute output
	// path supplied by the harness. It does not affect selection or queue state.
	// Only a diagnostic build writes it; in a player build active() is false and no row is made.
	class tag_trace
	{
		pbd::diagnostic_output output;
		std::mutex mutex;
		std::map<u32, u64> active_sequences;
		u64 ordinal = 0;
		// Set when the file opens and cleared by a failed write. The rows read it before they lock, so a game without
		// the trace formats, locks and tracks nothing for it.
		std::atomic<bool> enabled{false};
		tag_trace() noexcept;
		void write_locked(std::string text) noexcept;

	public:
		static tag_trace& get() noexcept;
		// Callers that read values only for the trace ask first.
		bool active() const noexcept;
		void produce(const frame_tag_queue::record& tag, u32 caller_thread, u32 owner_thread,
			u32 gcm_begin, u32 gcm_end, u32 gcm_current, u32 rsx_get, u32 rsx_put) noexcept;
		void token_state(const char* state, const frame_tag_queue::record& tag, u64 guest_flip = 0,
			const char* disposition = "none", u32 width = 0, u32 height = 0, u32 guest_pitch = 0,
			u32 capture_pitch = 0, u32 format = 0, const char* fence = "none") noexcept;
		void phase(const char* type, u32 caller_thread, u32 owner_thread, u32 boundary, u64 context,
			u32 gcm_begin, u32 gcm_end, u32 gcm_current, u32 rsx_get, u32 rsx_put) noexcept;
		void consume(const frame_tag_queue::record& tag, u64 guest_flip, bool skipped, bool replay_withhold, u32 withhold_left,
			u32 rsx_get, u32 rsx_put) noexcept;
		void present(u64 context, u64 guest_flip, u32 buffer, u64 sequence, u32 boundary, bool live) noexcept;
	};
	// Renderer flip ordinals restart at every load; a capture callback publishes the base for generations loaded from
	// that capture.
	inline std::atomic<u64> flip_base{0};
	inline std::atomic<u64> last_reported_flip{0};
} // namespace pbd::frame_presentation
