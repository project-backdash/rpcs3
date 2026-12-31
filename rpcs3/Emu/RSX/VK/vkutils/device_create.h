#pragma once

#include <array>
#include <string_view>
#include <vulkan/vulkan_core.h>

namespace vk
{
	struct device_creation
	{
		VkResult result;
		bool dropped_exclusive;
	};

	inline constexpr std::array<float, 2> queue_priorities{0.f, 0.f};

	template <typename Create>
	device_creation create_logical_device(VkPhysicalDevice gpu, const VkDeviceCreateInfo& info, VkDevice& device, Create create)
	{
		const auto result = create(gpu, &info, nullptr, &device);
		// Fullscreen exclusive follows any present-wait extensions. Only the last name may be dropped.
		if (result != VK_ERROR_EXTENSION_NOT_PRESENT || !info.enabledExtensionCount ||
			std::string_view(info.ppEnabledExtensionNames[info.enabledExtensionCount - 1]) != "VK_EXT_full_screen_exclusive")
		{
			return {result, false};
		}

		auto stock = info;
		--stock.enabledExtensionCount;
		return {create(gpu, &stock, nullptr, &device), true};
	}
} // namespace vk
