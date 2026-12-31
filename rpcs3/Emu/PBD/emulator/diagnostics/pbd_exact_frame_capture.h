#pragma once

#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"

// The captures that name the exact frame they hold: one frame by its flip or input counter, or several by their place in a
// session segment. They wait for the whole device before they read, so only a diagnostic build includes this file.
namespace pbd::frame_presentation
{
	// Rejection also runs after a failed allocation and during teardown.
	template <typename Flag, typename Output, typename Build>
	void finish_target(Flag&& done, Output& output, Build build) noexcept
	{
		done = true;
		output.write_row(build);
	}

	// One frame chosen by the renderer's guest flip ordinal, or by its input counter. The PBD_PRESENT_OUTPUT capture runs
	// beside it unchanged.
	class identity_capture : public image_capture<identity_capture>
	{
		friend class image_capture<identity_capture>;
		u64 requested_flip = 0;
		u64 selected_flip = 0;
		u32 requested_counter = 0, requested_segment = 0, selected_counter = 0, selected_boundary = ~u32{0};
		u64 selected_sequence = 0;
		frame_tag_queue::record selected_token{};
		std::unique_ptr<counter_epoch_selector> counter_selector;
		bool counter_selection = false;
		bool enabled = false, finished = false;
		// PBD_PRESENT_IDENTITY_ANYTIME=1 lets a frame inside the measured window be captured (presented-frame check after a
		// rollback); the readback disturbs that run's timing, which such a run ignores.
		bool anytime = false;
		void reject(u64 actual, const char* reason) noexcept;
		identity_capture() noexcept;

	public:
		// Called once per real guest flip, before deciding whether GPU readback is
		// required. A missed or premature requested ordinal is an explicit failure.
		bool wants_frame(u64 actual, u64 queued_context = ~u64{0}, u64 queued_sequence = 0, u32 queued_boundary = ~u32{0}, bool queued_live = false,
			const frame_tag_queue::record& token = {}) noexcept;
		// `fence` names the GPU-completion wait performed before the host read; a
		// failed wait rejects the capture instead of writing possibly-stale pixels.
		void append(const std::vector<u8>& pixels, u32 width, u32 height, bool bgra, u32 buffer, u64 flip, u32 guest_pitch = 0, u32 format = 0,
			const char* fence = "flush_command_queue_hard_sync", bool fence_ok = true) noexcept;
	};

	// Several frozen targets per run, keyed by session segment and offset; each ends as a frame, a rejection or a
	// missed row.
	class target_capture : public image_capture<target_capture>
	{
		friend class image_capture<target_capture>;
		u32 segment = 0;
		std::vector<u32> offsets;
		std::vector<bool> done;
		bool enabled = false, finished = false;
		int selected = -1;
		u64 selected_flip = 0;
		frame_tag_queue::record selected_token{};
		void row(const std::string& text) noexcept;
		void close_target(usz i, const char* type, const char* reason) noexcept;
		target_capture() noexcept;

	public:
		~target_capture();
		bool wants_frame(u64 flip, const frame_tag_queue::record& token) noexcept;
		void append(const std::vector<u8>& pixels, u32 width, u32 height, bool bgra, u32 buffer, u64 flip, u32 guest_pitch, u32 format,
			const char* fence, bool fence_ok) noexcept;
	};
} // namespace pbd::frame_presentation
