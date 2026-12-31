#include "stdafx.h"
#include "pbd_frame_readback.h"
#include "VKHelpers.h"
#include "vkutils/barriers.h"
#include "vkutils/commands.h"
#include "vkutils/device.h"
#include "vkutils/image.h"
#include "vkutils/image_helpers.h"
#include "util/pbd_frame_copy.h"

#include <algorithm>
#include <array>

namespace pbd
{
	namespace
	{
		// Makes the copy readable by the CPU once the frame has completed.
		void copy_reaches_host(const vk::command_buffer& commands, VkBuffer buffer, u64 size)
		{
			vk::insert_buffer_memory_barrier(commands, buffer, 0, size, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
		}
	} // namespace

	pixel_order pixel_order_of(VkFormat format) noexcept
	{
		switch (format)
		{
		case VK_FORMAT_B8G8R8A8_UNORM:
		case VK_FORMAT_B8G8R8A8_SRGB:
			return pixel_order::bgra;
		case VK_FORMAT_R8G8B8A8_UNORM:
		case VK_FORMAT_R8G8B8A8_SRGB:
			return pixel_order::rgba;
		default:
			return pixel_order::unknown;
		}
	}

	bool frame_readback::create(const vk::render_device& device, u64 size)
	{
		m_buffer.reset();
		return pbd::clips::submit_readback([&]
			{
				auto made = std::make_unique<vk::buffer>(device, size, device.get_memory_mapping().host_visible_coherent,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
					vk::VK_BUFFER_CREATE_ALLOW_NULL_RPCS3 | vk::VK_BUFFER_CREATE_IGNORE_VMEM_PRESSURE_RPCS3, vk::VMM_ALLOCATION_POOL_UNDEFINED);
				if (!made->value)
					return false;
				m_buffer = std::move(made);
				return true;
			});
	}

	void frame_readback::copy_area(const vk::command_buffer& commands, vk::image& image, u32 left, u32 width, u32 height)
	{
		VkBufferImageCopy region{};
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.layerCount = 1;
		region.imageOffset = {static_cast<s32>(left), 0, 0};
		region.imageExtent = {width, height, 1};
		const auto layout = image.current_layout;
		vk::change_image_layout(commands, &image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
		vk::copy_image_to_buffer(commands, &image, m_buffer.get(), region);
		copy_reaches_host(commands, m_buffer->value, u64{width} * height * 4);
		vk::change_image_layout(commands, &image, layout);
	}

	void frame_readback::copy_points(const vk::command_buffer& commands, VkImage image, std::span<const VkOffset2D> points)
	{
		// The image has left its own layout by now, so nothing here may allocate.
		std::array<VkBufferImageCopy, 16> regions{};
		for (usz first = 0; first < points.size(); first += regions.size())
		{
			const usz count = std::min(regions.size(), points.size() - first);
			for (usz i = 0; i < count; ++i)
			{
				auto& region = regions[i];
				region.bufferOffset = (first + i) * 4;
				region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				region.imageSubresource.layerCount = 1;
				region.imageOffset = {points[first + i].x, points[first + i].y, 0};
				region.imageExtent = {1, 1, 1};
			}
			vkCmdCopyImageToBuffer(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_buffer->value, static_cast<u32>(count), regions.data());
		}
		copy_reaches_host(commands, m_buffer->value, points.size() * 4);
	}

	const u8* frame_readback::map(u64 size)
	{
		return m_buffer ? static_cast<const u8*>(m_buffer->memory->map(0, size, true)) : nullptr;
	}

	void frame_readback::unmap()
	{
		m_buffer->unmap();
	}
} // namespace pbd
