#pragma once

#include "VKGSRenderTypes.hpp"
#include "vkutils/buffer_object.h"

#include "Emu/PBD/core/display/pbd_screen_check.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <atomic>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace vk
{
	class image;
}

namespace pbd
{
	// The byte order of the 8-bit colour formats a readback can take.
	enum class pixel_order
	{
		unknown,
		rgba,
		bgra
	};
	pixel_order pixel_order_of(VkFormat format) noexcept;

	// Takes pixels of an image while a frame is drawn. The copy is one of the frame's own commands and is read once that
	// frame has completed, so nothing here flushes a queue or waits for the device.
	class frame_readback
	{
		std::unique_ptr<vk::buffer> m_buffer;

	public:
		explicit operator bool() const noexcept
		{
			return !!m_buffer;
		}
		// False without memory for it: the picture is optional and the frame goes on without it.
		bool create(const vk::render_device& device, u64 size);
		void release() noexcept
		{
			m_buffer.reset();
		}
		// `width` x `height` pixels from the top row on, starting at column `left`, without gaps between the rows.
		void copy_area(const vk::command_buffer& commands, vk::image& image, u32 left, u32 width, u32 height);
		// One pixel at each point, in the order of the points. The image is in the transfer source layout.
		void copy_points(const vk::command_buffer& commands, VkImage image, std::span<const VkOffset2D> points);
		// The first `size` bytes, or nullptr when they cannot be read.
		const u8* map(u64 size);
		void unmap();
	};

	// One slot for each of the renderer's frame contexts.
	template <class Slot>
	class frame_slots
	{
		std::vector<Slot> m_slots;

		static usz index_of(const std::vector<vk::frame_context_t>& frames, const vk::frame_context_t* frame)
		{
			return static_cast<usz>(frame - frames.data());
		}

	public:
		// The slot of the frame being drawn; nullptr for a context that is not one of `frames`, or without memory for the slots.
		Slot* record(const std::vector<vk::frame_context_t>& frames, const vk::frame_context_t* frame)
		{
			if (!frame || frames.empty() || index_of(frames, frame) >= frames.size())
				return nullptr;
			const auto resize = [&]
			{
				m_slots.resize(frames.size());
			};
			if (m_slots.size() != frames.size() && !pbd::try_optional(resize))
				return nullptr;
			return &m_slots[index_of(frames, frame)];
		}
		// The slot of a completed frame; nullptr when none was made for it.
		Slot* completed(const std::vector<vk::frame_context_t>& frames, const vk::frame_context_t* frame)
		{
			if (m_slots.empty() || frames.empty() || index_of(frames, frame) >= m_slots.size())
				return nullptr;
			return &m_slots[index_of(frames, frame)];
		}
		auto begin() noexcept
		{
			return m_slots.begin();
		}
		auto end() noexcept
		{
			return m_slots.end();
		}
		void clear() noexcept
		{
			m_slots.clear();
		}
	};

#ifdef PBD_DIAGNOSTIC_BUILD
	// Black-frame probe (pbd_black_probe.cpp): a sparse grid of the frame's image.
	struct black_probe_slot
	{
		frame_readback pixels;
		bool pending = false;
		u32 kind = 0, marker = 0, index = 0, w = 0, h = 0, fmt = 0, src = 0;
		u64 flip = 0, t_ns = 0;
	};
#endif
	// A picture a player asked for (Emu/PBD/emulator/customs/pbd_custom_photo.h).
	struct photo_slot
	{
		frame_readback pixels;
		u64 ticket = 0, generation = 0, flip = 0;
		u32 width = 0, height = 0;
		bool bgra = false;
	};
	// On-screen check (Emu/PBD/core/display/pbd_screen_check.h): when the game host asks, the check's 16 points of the image
	// about to be presented, overlays included.
	struct screen_check_slot
	{
		frame_readback pixels;
		bool pending = false, bgra = false;
		screen_check::frame_colours colours;
	};
	// A frame of a clip. The buffer stays mapped and is leased until the copy thread has taken its pixels.
	struct clip_readback
	{
		frame_readback pixels;
		const void* mapped = nullptr;
		std::shared_ptr<std::atomic<bool>> copying = std::make_shared<std::atomic<bool>>(false);
		const vk::frame_context_t* frame = nullptr; // The frame context whose completion makes the copy readable.
		u32 width = 0, height = 0;
		bool pending = false, bgra = false;
		u64 time_us = 0;
		void release() noexcept
		{
			if (std::exchange(mapped, nullptr))
				pixels.unmap();
			pixels.release();
		}
		~clip_readback()
		{
			release();
		}
	};
} // namespace pbd
