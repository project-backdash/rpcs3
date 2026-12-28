#pragma once

#include <string_view>
#include <vulkan/vulkan_core.h>

namespace vk
{
	struct device_creation
	{
		VkResult result;
		bool dropped_exclusive;
	};

	inline device_creation create_logical_device(VkPhysicalDevice gpu, const VkDeviceCreateInfo& info, VkDevice& device)
	{
		const auto result = vkCreateDevice(gpu, &info, nullptr, &device);
		// The Windows request appends fullscreen exclusive to the stock list. A
		// diagnostic present-wait chain has further extensions and must stay intact.
		if (result != VK_ERROR_EXTENSION_NOT_PRESENT || !info.enabledExtensionCount ||
			std::string_view(info.ppEnabledExtensionNames[info.enabledExtensionCount - 1]) != "VK_EXT_full_screen_exclusive")
		{
			return {result, false};
		}

		auto stock = info;
		--stock.enabledExtensionCount;
		return {vkCreateDevice(gpu, &stock, nullptr, &device), true};
	}
} // namespace vk
