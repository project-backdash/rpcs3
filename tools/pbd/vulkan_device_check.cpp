// Standalone test. Supply vkCreateDevice here instead of linking the Vulkan loader.
#include "Emu/RSX/VK/vkutils/device_create.h"

#include <cstdio>
#include <cstdlib>
#include <string_view>

static int calls;
static int failures;
static VkResult first, second;
static VkDeviceCreateInfo request{};
static VkPhysicalDevice adapter = reinterpret_cast<VkPhysicalDevice>(123);
static VkDevice handle = reinterpret_cast<VkDevice>(456);

static void check(bool ok, const char* what)
{
	if (!ok)
	{
		std::fprintf(stderr, "FAIL %s\n", what);
		failures++;
	}
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo* info,
	const VkAllocationCallbacks* allocator, VkDevice* out)
{
	if (++calls > 2)
		std::abort();
	check(gpu == adapter && !allocator && info->pNext == request.pNext && info->pEnabledFeatures == request.pEnabledFeatures &&
			  info->pQueueCreateInfos == request.pQueueCreateInfos && info->queueCreateInfoCount == request.queueCreateInfoCount,
		"adapter, queues, allocator and features preserved");
	const auto count = request.enabledExtensionCount - (calls == 2 ? 1u : 0u);
	check(info->enabledExtensionCount == count, "expected extension count");
	for (unsigned i = 0; i < count && i < info->enabledExtensionCount; ++i)
		check(std::string_view(info->ppEnabledExtensionNames[i]) == request.ppEnabledExtensionNames[i], "stock extension preserved");
	const auto result = calls == 1 ? first : second;
	*out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
	return result;
}

int main()
{
	const float priority = 0;
	VkDeviceQueueCreateInfo queue{};
	queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queue.queueFamilyIndex = 3;
	queue.queueCount = 1;
	queue.pQueuePriorities = &priority;
	VkPhysicalDeviceFeatures features{};
	VkPhysicalDeviceVulkan12Features extra{};
	extra.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
	const char* extensions[] = {"VK_KHR_swapchain", "VK_EXT_custom_border_color", "VK_EXT_conditional_rendering",
		"VK_EXT_depth_range_unrestricted", "VK_EXT_external_memory_host", "VK_EXT_shader_stencil_export",
		"VK_KHR_synchronization2", "VK_EXT_full_screen_exclusive"};
	request.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	request.pNext = &extra;
	request.pEnabledFeatures = &features;
	request.ppEnabledExtensionNames = extensions;
	request.pQueueCreateInfos = &queue;
	request.queueCreateInfoCount = 1;
	auto run = [&](unsigned count, VkResult initial, VkResult retry, int expected_calls, const char* name)
	{
		request.enabledExtensionCount = count;
		first = initial;
		second = retry;
		calls = 0;
		VkDevice device{};
		const auto outcome = vk::create_logical_device(adapter, request, device);
		const auto expected = expected_calls == 1 ? first : second;
		std::printf("%s calls=%d result=%d dropped=%d\n", name, calls, int(outcome.result), int(outcome.dropped_exclusive));
		check(calls == expected_calls && outcome.result == expected && (device == handle) == (expected == VK_SUCCESS), name);
		check(outcome.dropped_exclusive == (expected_calls == 2), "report whether fullscreen exclusive was removed");
		check(request.enabledExtensionCount == count, "caller request unchanged");
	};
	const auto missing = VK_ERROR_EXTENSION_NOT_PRESENT;
	run(8, VK_SUCCESS, missing, 1, "success");
	run(8, missing, VK_SUCCESS, 2, "exclusive unsupported");
	run(7, missing, VK_SUCCESS, 1, "stock extension missing");
	run(8, missing, missing, 2, "persistent refusal");
	run(8, missing, VK_ERROR_FEATURE_NOT_PRESENT, 2, "last result wins");
	run(8, VK_ERROR_OUT_OF_HOST_MEMORY, VK_SUCCESS, 1, "host memory");
	run(8, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_SUCCESS, 1, "device memory");
	run(8, VK_ERROR_FEATURE_NOT_PRESENT, VK_SUCCESS, 1, "missing feature");
	run(0, missing, VK_SUCCESS, 1, "no extensions");
	return failures ? 1 : 0;
}
