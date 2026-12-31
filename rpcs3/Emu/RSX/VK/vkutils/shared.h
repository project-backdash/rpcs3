// Modified by Project Backdash, 2026-12-29.
#pragma once

#include "../VulkanAPI.h"
#include <string>

namespace vk
{
#define CHECK_RESULT(expr) { VkResult _res = (expr); if (_res != VK_SUCCESS) vk::die_with_error(_res); }
#define CHECK_RESULT_EX(expr, msg) { VkResult _res = (expr); if (_res != VK_SUCCESS) vk::die_with_error(_res, msg); }

	// Reports a failed API call. Returns true if the device cannot continue, false if the error is only logged.
	bool die_with_error(VkResult error_code, std::string message = {}, std::source_location src_loc = std::source_location::current());

	// PBD: a call the driver refused for want of memory. The device itself is still usable.
	constexpr bool out_of_memory(VkResult result)
	{
		return result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY;
	}

	// PBD: while one lives, a call on this thread that is refused for memory is noted here and the device is kept. The owner
	// asks refused() afterwards and drops what it made. A lost device is reported as ever.
	class optional_allocations
	{
		optional_allocations* m_outer;
		bool m_refused = false;
		friend bool die_with_error(VkResult, std::string, std::source_location);

	public:
		bool refused() const
		{
			return m_refused;
		}
		optional_allocations();
		~optional_allocations();
		optional_allocations(const optional_allocations&) = delete;
		optional_allocations& operator=(const optional_allocations&) = delete;
	};

	void arm_device_loss_protection();
	void disable_device_loss_protection();

	VKAPI_ATTR VkBool32 VKAPI_CALL dbgFunc(VkFlags msgFlags, VkDebugReportObjectTypeEXT objType,
	                                       u64 srcObject, usz location, s32 msgCode,
	                                       const char *pLayerPrefix, const char *pMsg, void *pUserData);

	VkBool32 BreakCallback(VkFlags msgFlags, VkDebugReportObjectTypeEXT objType,
		u64 srcObject, usz location, s32 msgCode,
		const char* pLayerPrefix, const char* pMsg,
		void* pUserData);
}
