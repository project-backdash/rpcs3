// Modified by Project Backdash, 2026-12-10 to 2026-12-28.
#pragma once

#include <util/types.hpp>
#include <util/logs.hpp>
#include <atomic>
#include <deque>
#include <unordered_map>
#include "Emu/PBD/core/display/pbd_black_probe.h"
#include "Emu/PBD/core/rollback/pbd_frame_tags.h"

enum class thread_state : u32;
template <typename T>
class named_thread;

namespace rsx
{
	enum class surface_antialiasing : u8;

	struct surface_scaling_config_t;

	struct framebuffer_dimensions_t
	{
		u16 width;
		u16 height;
		u8 samples_x;
		u8 samples_y;

		inline u32 samples_total() const
		{
			return static_cast<u32>(width) * height * samples_x * samples_y;
		}

		inline bool operator > (const framebuffer_dimensions_t& that) const
		{
			return samples_total() > that.samples_total();
		}

		std::string to_string(bool skip_aa_suffix = false) const;

		static framebuffer_dimensions_t make(u16 width, u16 height, rsx::surface_antialiasing aa);
	};

	struct framebuffer_statistics_t
	{
		std::unordered_map<rsx::surface_antialiasing, framebuffer_dimensions_t> data;

		// Replace the existing data with this input if it is greater than what is already known
		void add(u16 width, u16 height, rsx::surface_antialiasing aa);

		// Returns a formatted string representing the statistics collected over the frame.
		std::string to_string(const surface_scaling_config_t& scaling_config, bool squash) const;
	};

	struct frame_statistics_t
	{
		u32 draw_calls;
		u32 submit_count;

		s64 setup_time;
		s64 vertex_upload_time;
		s64 textures_upload_time;
		s64 draw_exec_time;
		s64 flip_time;

		u32 vertex_cache_request_count;
		u32 vertex_cache_miss_count;

		u32 program_cache_lookups_total;
		u32 program_cache_lookups_ellided;

		framebuffer_statistics_t framebuffer_stats;
	};

	struct frame_skip_state
	{
		bool skip_current_frame = false;
		s32 skip_frame_ctr = 0;

		void advance(s32 draw, s32 skip, bool withheld)
		{
			if (++skip_frame_ctr >= draw)
				skip_frame_ctr = -skip;
			skip_current_frame = withheld || skip_frame_ctr < 0;
		}
	};

	struct frame_time_t
	{
		u64 preempt_count;
		u64 timestamp;
		u64 tsc;
	};

	// The producer stores the marker before publishing the count. A CALL can put GET at zero,
	// so even the first slot must be visible before its low word is compared.
	inline u64 correction_marker(const auto& pacing, u32 read)
	{
		if (read == pacing.marker_write.load(std::memory_order_acquire))
			return 0;
		return pacing.markers[read % pacing.markers.size()].load(std::memory_order_acquire);
	}

	// A vblank poll owns no frame. Only the flip that passes this gate consumes the queued buffer.
	// With a frame limit of its own (fast playback, a watch catching up) a flip already waiting for its vblank goes out too.
	inline bool defer_flip(bool by_vblank, bool vsync, u64 current, u64& first, u64& notifications)
	{
		if (!by_vblank)
		{
			// A rate change may release several queued flips together.
			if (!notifications)
				notifications = 1;
			first = umax;
			return false;
		}
		if (first == umax)
		{
			first = current;
			notifications = 1;
		}
		if (vsync && first == current)
			return true;
		first = umax;
		return false;
	}

	struct display_flip_info_t
	{
		struct queued_buffer
		{
			u32 buffer;
			pbd::frame_presentation::frame_tag_queue::record pbd_token;
			pbd::black_probe::tag pbd_probe;
			bool skip;
		};
		std::deque<queued_buffer> buffer_queue;
		pbd::frame_presentation::frame_tag_queue::record pbd_token{};
		u64 pbd_context = ~u64{0};
		u64 pbd_sequence = 0;
		u32 pbd_boundary = ~u32{0};
		bool pbd_live = false;
		pbd::black_probe::tag pbd_probe; // of the popped buffer
		u32 buffer;
		bool skip_frame;
		bool emu_flip;
		bool in_progress;
		frame_statistics_t stats;

		inline void push(queued_buffer entry)
		{
			buffer_queue.push_back(entry);
		}

		inline bool pop(u32 _buffer)
		{
			if (buffer_queue.empty())
			{
				return false;
			}

			do
			{
				const auto index = buffer_queue.front();
				buffer_queue.pop_front();

				if (index.buffer == _buffer)
				{
					buffer = _buffer;
					pbd_token = index.pbd_token;
					pbd_context = pbd_token.context;
					pbd_sequence = pbd_token.sequence;
					pbd_boundary = pbd_token.boundary;
					pbd_live = pbd_token.live;
					pbd_probe = index.pbd_probe;
					skip_frame = index.skip;
					return true;
				}
			} while (!buffer_queue.empty());

			// Need to observe this happening in the wild
			rsx_log.error("Display queue was discarded while not empty!");
			return false;
		}
	};

	class vblank_thread
	{
		std::shared_ptr<named_thread<std::function<void()>>> m_thread;

	public:
		vblank_thread() = default;
		vblank_thread(const vblank_thread&) = delete;

		void set_thread(std::shared_ptr<named_thread<std::function<void()>>> thread);

		// PBD: wake the vblank thread's poll so a virtual vblank credit is served at
		// once instead of at the next poll (see pbd::replay_pacing::channel::grant_now).
		void notify();

		vblank_thread& operator=(thread_state);
		vblank_thread& operator=(const vblank_thread&) = delete;
	};
}
