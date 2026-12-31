// Modified by Project Backdash, 2026-12-10 to 2026-12-29.
#include "stdafx.h"
#include "swapchain.h"
#include "../pbd_surface.h"
#include "Emu/system_config.h"
#include "Emu/PBD/platform/display/pbd_presentation_journal.h"
#include "Emu/PBD/core/display/pbd_swapchain_rebuild.h"
#include "pbd_present_wait.h"

namespace vk
{
	// Swapchain image RPCS3
	swapchain_image_RPCS3::swapchain_image_RPCS3(render_device& dev, const memory_type_mapping& memory_map, u32 width, u32 height)
		:image(dev, memory_map.device_local, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_IMAGE_TYPE_2D, VK_FORMAT_B8G8R8A8_UNORM, width, height, 1, 1, 1,
			VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_TILING_OPTIMAL,
			VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 0, VMM_ALLOCATION_POOL_SWAPCHAIN)
	{
		m_width = width;
		m_height = height;
		current_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

		m_dma_buffer = std::make_unique<buffer>(dev, m_width * m_height * 4, memory_map.host_visible_coherent,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, VMM_ALLOCATION_POOL_SWAPCHAIN);
	}

	void swapchain_image_RPCS3::do_dma_transfer(command_buffer& cmd)
	{
		VkBufferImageCopy copyRegion = {};
		copyRegion.bufferOffset = 0;
		copyRegion.bufferRowLength = m_width;
		copyRegion.bufferImageHeight = m_height;
		copyRegion.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		copyRegion.imageOffset = {};
		copyRegion.imageExtent = { m_width, m_height, 1 };

		change_layout(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
		vkCmdCopyImageToBuffer(cmd, value, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_dma_buffer->value, 1, &copyRegion);
		change_layout(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	}

	u32 swapchain_image_RPCS3::get_required_memory_size() const
	{
		return m_width * m_height * 4;
	}

	void* swapchain_image_RPCS3::get_pixels()
	{
		return m_dma_buffer->map(0, VK_WHOLE_SIZE);
	}

	void swapchain_image_RPCS3::free_pixels()
	{
		m_dma_buffer->unmap();
	}

	// swapchain BASE
	swapchain_base::swapchain_base(physical_device& gpu, u32 present_queue, u32 graphics_queue, u32 transfer_queue, VkFormat format)
	{
		dev.create(gpu, graphics_queue, present_queue, transfer_queue);
		m_surface_format = format;
	}

	// NATIVE swapchain base
	VkResult native_swapchain_base::acquire_next_swapchain_image(VkSemaphore /*semaphore*/, u64 /*timeout*/, u32* result)
	{
		u32 index = 0;
		for (auto& p : swapchain_images)
		{
			if (!p.first)
			{
				p.first = true;
				*result = index;
				return VK_SUCCESS;
			}

			++index;
		}

		return VK_NOT_READY;
	}

	void native_swapchain_base::init_swapchain_images(render_device& dev, u32 preferred_count)
	{
		swapchain_images.resize(preferred_count);
		for (auto& img : swapchain_images)
		{
			img.second = std::make_unique<swapchain_image_RPCS3>(dev, dev.get_memory_mapping(), m_width, m_height);
			img.first = false;
		}
	}

	// WSI implementation
	void swapchain_WSI::init_swapchain_images(render_device& dev, u32 /*preferred_count*/)
	{
		const auto vk_images = pbd::swapchain_rebuild::images<VkImage>([&](u32* count, VkImage* values)
			{
				m_last_create_result = _vkGetSwapchainImagesKHR(dev, m_vk_swapchain, count, values);
				return m_last_create_result == VK_SUCCESS;
			});
		swapchain_images.resize(vk_images.size());
		for (usz i = 0; i < vk_images.size(); ++i)
		{
			swapchain_images[i].value = vk_images[i];
		}
	}

	swapchain_WSI::swapchain_WSI(vk::physical_device& gpu, u32 present_queue, u32 graphics_queue, u32 transfer_queue, VkSurfaceKHR surface, bool force_wm_reporting_off)
		: WSI_swapchain_base(gpu, present_queue, graphics_queue, transfer_queue)
	{
		_vkCreateSwapchainKHR = reinterpret_cast<PFN_vkCreateSwapchainKHR>(vkGetDeviceProcAddr(dev, "vkCreateSwapchainKHR"));
		_vkDestroySwapchainKHR = reinterpret_cast<PFN_vkDestroySwapchainKHR>(vkGetDeviceProcAddr(dev, "vkDestroySwapchainKHR"));
		_vkGetSwapchainImagesKHR = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(vkGetDeviceProcAddr(dev, "vkGetSwapchainImagesKHR"));
		_vkAcquireNextImageKHR = reinterpret_cast<PFN_vkAcquireNextImageKHR>(vkGetDeviceProcAddr(dev, "vkAcquireNextImageKHR"));
		_vkQueuePresentKHR = reinterpret_cast<PFN_vkQueuePresentKHR>(vkGetDeviceProcAddr(dev, "vkQueuePresentKHR"));

		m_surface = surface;

		if (!force_wm_reporting_off)
		{
			switch (gpu.get_driver_vendor())
			{
			case driver_vendor::AMD:
			case driver_vendor::INTEL:
			case driver_vendor::RADV:
			case driver_vendor::MVK:
				break;
			case driver_vendor::ANV:
			case driver_vendor::NVIDIA:
				m_wm_reports_flag = true;
				break;
			default:
				break;
			}
		}
	}

	void swapchain_WSI::destroy(bool)
	{
		if (VkDevice pdev = dev)
		{
			if (m_vk_swapchain)
			{
				pbd::present_wait::tracer::get().retire(m_vk_swapchain);
				_vkDestroySwapchainKHR(pdev, m_vk_swapchain, nullptr);
			}

			dev.destroy();
		}
	}

	bool swapchain_WSI::replace_surface(const std::function<VkSurfaceKHR()>& make)
	{
		if (m_vk_swapchain)
		{
			swapchain_images.clear();
			pbd::present_wait::tracer::get().retire(m_vk_swapchain);
			_vkDestroySwapchainKHR(dev, m_vk_swapchain, nullptr);
			m_vk_swapchain = VK_NULL_HANDLE;
		}
		m_surface = make();
		if (!m_surface)
			return false;
		VkBool32 supported = VK_FALSE;
		vkGetPhysicalDeviceSurfaceSupportKHR(dev.gpu(), dev.get_present_queue_family(), m_surface, &supported);
		return supported != VK_FALSE;
	}

	static bool surface_lost(VkResult result, VkResult& last)
	{
		return pbd::swapchain_rebuild::surface_lost(result, VK_ERROR_SURFACE_LOST_KHR, last, [](VkResult asked)
			{
				CHECK_RESULT(asked);
			});
	}

	std::optional<std::pair<VkSurfaceCapabilitiesKHR, bool>> swapchain_WSI::init_surface_capabilities()
	{
		const auto lost = [this](VkResult asked)
		{
			return surface_lost(asked, m_last_create_result);
		};
#ifdef _WIN32
		// PBD: the full-screen exclusive structures are valid only with VK_EXT_full_screen_exclusive enabled, which the device
		// does when it supports it and the setting is not Automatic (device.cpp).
		if (dev.get_full_screen_exclusive_support())
		{
			HMONITOR hmonitor = MonitorFromWindow(window_handle, MONITOR_DEFAULTTOPRIMARY);
			if (hmonitor)
			{
				VkSurfaceCapabilities2KHR pSurfaceCapabilities = {};
				pSurfaceCapabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;

				VkPhysicalDeviceSurfaceInfo2KHR pSurfaceInfo = {};
				pSurfaceInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
				pSurfaceInfo.surface = m_surface;

				VkSurfaceCapabilitiesFullScreenExclusiveEXT full_screen_exclusive_capabilities = {};
				VkSurfaceFullScreenExclusiveWin32InfoEXT full_screen_exclusive_win32_info = {};
				full_screen_exclusive_capabilities.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_FULL_SCREEN_EXCLUSIVE_EXT;

				pSurfaceCapabilities.pNext = &full_screen_exclusive_capabilities;

				full_screen_exclusive_win32_info.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT;
				full_screen_exclusive_win32_info.hmonitor = hmonitor;

				pSurfaceInfo.pNext = &full_screen_exclusive_win32_info;

				auto getPhysicalDeviceSurfaceCapabilities2KHR = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR>(
					vkGetInstanceProcAddr(dev.gpu(), "vkGetPhysicalDeviceSurfaceCapabilities2KHR")
					);
				ensure(getPhysicalDeviceSurfaceCapabilities2KHR);
				if (lost(getPhysicalDeviceSurfaceCapabilities2KHR(dev.gpu(), &pSurfaceInfo, &pSurfaceCapabilities)))
					return std::nullopt;

				return std::pair{pSurfaceCapabilities.surfaceCapabilities, !!full_screen_exclusive_capabilities.fullScreenExclusiveSupported};
			}
			else
			{
				rsx_log.warning("Swapchain: failed to get monitor for the window");
			}
		}
#endif
		VkSurfaceCapabilitiesKHR surface_descriptors = {};
		if (lost(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev.gpu(), m_surface, &surface_descriptors)))
			return std::nullopt;
		return std::pair{surface_descriptors, false};
	}

	bool swapchain_WSI::init()
	{
		m_last_create_result = VK_SUCCESS;
		if (dev.get_present_queue() == VK_NULL_HANDLE)
		{
			rsx_log.error("Cannot create WSI swapchain without a present queue");
			return false;
		}

		VkSwapchainKHR old_swapchain = m_vk_swapchain;
		vk::physical_device& gpu = const_cast<vk::physical_device&>(dev.gpu());

		const auto capabilities = init_surface_capabilities();
		if (!capabilities)
		{
			rsx_log.error("Swapchain: The window surface is lost");
			return false;
		}
		const auto [surface_descriptors, should_specify_exclusive_full_screen_mode] = *capabilities;

		if (surface_descriptors.maxImageExtent.width < m_width ||
			surface_descriptors.maxImageExtent.height < m_height)
		{
			rsx_log.error("Swapchain: Swapchain creation failed because dimensions cannot fit. Max = %d, %d, Requested = %d, %d",
				surface_descriptors.maxImageExtent.width, surface_descriptors.maxImageExtent.height, m_width, m_height);

			return false;
		}

		if (surface_descriptors.currentExtent.width != umax)
		{
			if (surface_descriptors.currentExtent.width == 0 || surface_descriptors.currentExtent.height == 0)
			{
				rsx_log.warning("Swapchain: Current surface extent is a null region. Is the window minimized?");
				return false;
			}

			m_width = surface_descriptors.currentExtent.width;
			m_height = surface_descriptors.currentExtent.height;
		}

		const auto listed = [this](VkResult result)
		{
			if (result == VK_INCOMPLETE)
			{
				m_last_create_result = result;
				return false;
			}
			return !surface_lost(result, m_last_create_result) && result == VK_SUCCESS;
		};
		const auto present_modes = pbd::surface::offered<VkPresentModeKHR>([&](u32* count, VkPresentModeKHR* modes)
			{
				return listed(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, m_surface, count, modes));
			});
		if (present_modes.empty())
			return false;

		// PBD: asked for each swapchain, since a new surface or another monitor can offer other pairs.
		const auto formats = pbd::surface::offered<VkSurfaceFormatKHR>([&](u32* count, VkSurfaceFormatKHR* pairs)
			{
				return listed(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, m_surface, count, pairs));
			});
		if (formats.empty())
		{
			rsx_log.error("Swapchain: The window surface offers no format");
			return false;
		}
		// Prefer BGRA8_UNORM to avoid sRGB compression (RADV)
		const auto surface_format = pbd::surface::choose_format(formats, VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}, VK_FORMAT_UNDEFINED);
		m_surface_format = surface_format.format;
		m_color_space = surface_format.colorSpace;

		VkPresentModeKHR swapchain_present_mode = VK_PRESENT_MODE_FIFO_KHR;
		std::vector<VkPresentModeKHR> preferred_modes;

		switch (g_cfg.video.vsync)
		{
		case vsync_mode::off:
			preferred_modes = { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR };
			break;
		case vsync_mode::adaptive:
			preferred_modes = { VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR };
			break;
		case vsync_mode::full:
		default:
			// FIFO is guaranteed to be supported, no need to go through a preference chain
			preferred_modes = {};
			break;
		}

		bool mode_found = false;
		for (VkPresentModeKHR preferred_mode : preferred_modes)
		{
			//Search for this mode in supported modes
			for (VkPresentModeKHR mode : present_modes)
			{
				if (mode == preferred_mode)
				{
					swapchain_present_mode = mode;
					mode_found = true;
					break;
				}
			}

			if (mode_found)
				break;
		}

		rsx_log.notice("Swapchain: present mode %d in use.", static_cast<int>(swapchain_present_mode));

		u32 nb_swap_images = surface_descriptors.minImageCount + 1;
		if (surface_descriptors.maxImageCount > 0)
		{
			//Try to negotiate for a triple buffer setup
			//In cases where the front-buffer isnt available for present, its better to have a spare surface
			nb_swap_images = std::max(surface_descriptors.minImageCount + 2u, 3u);

			if (nb_swap_images > surface_descriptors.maxImageCount)
			{
				// Application must settle for fewer images than desired:
				nb_swap_images = surface_descriptors.maxImageCount;
			}
		}

		VkSurfaceTransformFlagBitsKHR pre_transform = surface_descriptors.currentTransform;
		if (surface_descriptors.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
			pre_transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;

		VkSwapchainCreateInfoKHR swap_info = {};
		swap_info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
		swap_info.surface = m_surface;
		swap_info.minImageCount = nb_swap_images;
		swap_info.imageFormat = m_surface_format;
		swap_info.imageColorSpace = m_color_space;

		swap_info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		// PBD: the game host's on-screen check copies a few points of each presented image, overlays included
		// (VKPresent.cpp); a surface that cannot be copied from presents as before and the check judges the screen alone.
		m_readable = (surface_descriptors.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
		if (m_readable)
			swap_info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		swap_info.preTransform = pre_transform;
		swap_info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
		swap_info.imageArrayLayers = 1;
		swap_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
		swap_info.presentMode = swapchain_present_mode;
		swap_info.oldSwapchain = old_swapchain;
		swap_info.clipped = true;

		swap_info.imageExtent.width = std::max(m_width, surface_descriptors.minImageExtent.width);
		swap_info.imageExtent.height = std::max(m_height, surface_descriptors.minImageExtent.height);
		m_width = swap_info.imageExtent.width;
		m_height = swap_info.imageExtent.height;

#ifdef _WIN32
		VkSurfaceFullScreenExclusiveInfoEXT full_screen_exclusive_info = {};
		if (should_specify_exclusive_full_screen_mode)
		{
			vk_exclusive_fs_mode fs_mode = g_cfg.video.vk.exclusive_fullscreen_mode;
			ensure(fs_mode == vk_exclusive_fs_mode::enable || fs_mode == vk_exclusive_fs_mode::disable);

			full_screen_exclusive_info.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
			full_screen_exclusive_info.fullScreenExclusive =
				fs_mode == vk_exclusive_fs_mode::enable ? VK_FULL_SCREEN_EXCLUSIVE_ALLOWED_EXT : VK_FULL_SCREEN_EXCLUSIVE_DISALLOWED_EXT;

			swap_info.pNext = &full_screen_exclusive_info;
		}

		rsx_log.notice("Swapchain: requesting full screen exclusive mode %d.", static_cast<int>(full_screen_exclusive_info.fullScreenExclusive));
#endif

		// PBD (log only): the VSync queue diagnostic needs the requested setting, every mode the surface offers and the
		// image count negotiated (the latency VSync adds differs by a factor of two or more between GPUs and drivers). The
		// extents, transform and usage show what the surface offered when a driver keeps calling new swapchains suboptimal.
		{
			std::string pbd_modes;
			for (VkPresentModeKHR mode : present_modes)
				pbd_modes += fmt::format("%s%d", pbd_modes.empty() ? "" : ",", static_cast<int>(mode));
			const char* pbd_exclusive = !dev.get_full_screen_exclusive_support()  ? "not enabled" :
			                            should_specify_exclusive_full_screen_mode ? "enabled, surface supports it" :
			                                                                        "enabled, surface does not support it";
			rsx_log.notice("PBD swapchain: vsync setting %d, supported modes [%s], mode %d, images %u (surface min %u max %u), "
						   "extent %ux%u (current %ux%u, min %ux%u, max %ux%u), transform 0x%x (current 0x%x), usage 0x%x (supported 0x%x), "
						   "window size reports %s, full screen exclusive %s",
				static_cast<int>(g_cfg.video.vsync.get()), pbd_modes, static_cast<int>(swapchain_present_mode), nb_swap_images,
				surface_descriptors.minImageCount, surface_descriptors.maxImageCount, swap_info.imageExtent.width, swap_info.imageExtent.height,
				surface_descriptors.currentExtent.width, surface_descriptors.currentExtent.height, surface_descriptors.minImageExtent.width,
				surface_descriptors.minImageExtent.height, surface_descriptors.maxImageExtent.width, surface_descriptors.maxImageExtent.height,
				static_cast<u32>(pre_transform), static_cast<u32>(surface_descriptors.currentTransform), static_cast<u32>(swap_info.imageUsage),
				static_cast<u32>(surface_descriptors.supportedUsageFlags), m_wm_reports_flag ? "on" : "off", pbd_exclusive);
		}

		// Vulkan's own presentation, not a DXGI flip-model swap chain, in the mode chosen above (the run summary).
		// PBD: a driver that refuses the full-screen exclusive request still gets the swapchain it makes without one, and the
		// old swapchain is destroyed whatever the outcome (Emu/PBD/core/display/pbd_swapchain_rebuild.h). The new handle is written to a
		// local first, since a failed call leaves its output undefined; a failure leaves no swapchain and returns false.
		const void* const exclusive_request = swap_info.pNext;
		VkSwapchainKHR made = VK_NULL_HANDLE;
		const auto create = [&](bool exclusive, VkSwapchainKHR old)
		{
			swap_info.pNext = exclusive ? exclusive_request : nullptr;
			swap_info.oldSwapchain = old;
			const VkResult created = _vkCreateSwapchainKHR(dev, &swap_info, nullptr, &made);
			m_last_create_result = created;
			if (created == VK_SUCCESS)
				return true;
			made = VK_NULL_HANDLE;
			rsx_log.error("Swapchain: creation %sfailed with %d.", exclusive ? "with the full screen exclusive request " : "", static_cast<int>(created));
			return false;
		};
		const auto destroy = [this](VkSwapchainKHR swapchain)
		{
			swapchain_images.clear();
			pbd::present_wait::tracer::get().retire(swapchain);
			_vkDestroySwapchainKHR(dev, swapchain, nullptr);
		};

		m_vk_swapchain = VK_NULL_HANDLE;
		if (!pbd::swapchain_rebuild::create_replacing(old_swapchain, exclusive_request != nullptr, create, destroy))
			return false;

		m_vk_swapchain = made;
		init_swapchain_images(dev);
		if (swapchain_images.empty())
		{
			destroy(std::exchange(m_vk_swapchain, VK_NULL_HANDLE));
			return false;
		}
		pbd::presentation::journal::get().swapchain(false, static_cast<s32>(swapchain_present_mode));
		return true;
	}

	VkResult swapchain_WSI::present(VkSemaphore semaphore, u32 image)
	{
		VkPresentInfoKHR present = {};
		present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		present.pNext = nullptr;
		present.swapchainCount = 1;
		present.pSwapchains = &m_vk_swapchain;
		present.pImageIndices = &image;

		if (semaphore != VK_NULL_HANDLE)
		{
			present.waitSemaphoreCount = 1;
			present.pWaitSemaphores = &semaphore;
		}

		// PBD_PRESENT_WAIT_TRACE: each present carries an id the trace waits on until the frame is on screen.
		VkPresentIdKHR present_id = {};
		u64 id = 0;
		if (dev.get_present_wait_support())
		{
			id = pbd::present_wait::tracer::get().next_id();
			present_id.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR;
			present_id.swapchainCount = 1;
			present_id.pPresentIds = &id;
			present.pNext = &present_id;
		}

		const VkResult result = _vkQueuePresentKHR(dev.get_present_queue(), &present);
		if (id && (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR))
			pbd::present_wait::tracer::get().presented(m_vk_swapchain, id);
		return result;
	}
}
