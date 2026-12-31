#pragma once

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Utilities/File.h"
#include "../VulkanAPI.h"

#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

// PBD_PRESENT_WAIT_TRACE=<absolute path>: records, for every presented frame, when it was handed to the swapchain and when
// the driver reports it on screen (VK_KHR_present_wait), one JSON line each. Without the variable nothing is enabled and the
// present path is unchanged. The gap between the two times is the part of input latency that lies after the emulator: the
// window manager's composition and the display's own refresh. A player build has the calls but no trace behind them.
namespace pbd::present_wait
{
#ifdef PBD_DIAGNOSTIC_BUILD
	inline const std::filesystem::path::string_type& requested_path()
	{
		static const std::filesystem::path::string_type path = []
		{
			const auto value = pbd::configuration::current().find_native("PBD_PRESENT_WAIT_TRACE");
			if (value && *value && std::filesystem::path(value).is_absolute())
				return std::filesystem::path::string_type(value);
			return std::filesystem::path::string_type();
		}();
		return path;
	}

	inline bool requested()
	{
		return !requested_path().empty();
	}

	// One waiter thread per process: it waits on each presented frame in order and writes when the driver showed it. A
	// swapchain is retired (no further waits on it) before it is destroyed, so the waiter never touches a destroyed handle.
	class tracer
	{
		struct frame
		{
			VkSwapchainKHR swapchain;
			u64 id;
			u64 presented_ns;
		};

		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::deque<frame> m_frames;
		VkSwapchainKHR m_in_driver = VK_NULL_HANDLE; // the swapchain the waiter is waiting on, outside the lock
		VkSwapchainKHR m_retiring = VK_NULL_HANDLE;  // the swapchain about to be destroyed
		VkDevice m_device = VK_NULL_HANDLE;
		PFN_vkWaitForPresentKHR m_wait = nullptr;
		std::thread m_thread;
		bool m_stop = false;
		u64 m_next_id = 0;

		friend struct tracer_fixture;

		void run(auto& output) noexcept
		{
			if (!pbd::try_optional([&] { consume(output); }))
			{
				std::lock_guard lock(m_mutex);
				m_in_driver = VK_NULL_HANDLE;
				m_stop = true;
				m_frames.clear();
				m_wake.notify_all();
			}
		}

		void consume(auto& output)
		{
			std::unique_lock lock(m_mutex);
			while (true)
			{
				m_wake.wait(lock, [this]
					{
						return m_stop || !m_frames.empty();
					});
				if (m_stop)
					return;
				const frame next = m_frames.front();
				m_frames.pop_front();
				m_in_driver = next.swapchain;
				lock.unlock();
				// Bounded waits, so a retire never waits long for this thread to leave the driver.
				VkResult result = VK_TIMEOUT;
				for (int tries = 0; tries < 20 && result == VK_TIMEOUT; tries++)
				{
					result = m_wait(m_device, next.swapchain, next.id, 50'000'000);
					if (result == VK_TIMEOUT)
					{
						std::lock_guard check(m_mutex);
						if (m_stop || m_retiring == next.swapchain)
							break;
					}
				}
				const u64 shown_ns = pbd::steady_ns();
				lock.lock();
				m_in_driver = VK_NULL_HANDLE;
				m_wake.notify_all();
				if (m_retiring == next.swapchain)
					continue;
				// Only the copied times and id are needed from here. Retirement and presentation can proceed during I/O.
				lock.unlock();
				pbd::json::object_writer row;
				row.integer("id", next.id)
					.integer("presented_ns", next.presented_ns);
				if (result == VK_SUCCESS)
					row.integer("shown_ns", shown_ns)
						.fixed("ms", (shown_ns - next.presented_ns) / 1e6, 3);
				else
					row.integer("result", static_cast<int>(result));
				const std::string line = row.line();
				const bool complete = output.write_checked(line.data(), line.size()) == line.size();
				lock.lock();
				if (!complete)
				{
					m_stop = true;
					m_frames.clear();
					lock.unlock();
					std::fputs("PBD: present wait trace write failed\n", stderr);
					return;
				}
			}
		}

	public:
		static tracer& get()
		{
			static tracer value;
			return value;
		}

		~tracer()
		{
			{
				std::lock_guard lock(m_mutex);
				m_stop = true;
			}
			m_wake.notify_all();
			if (m_thread.joinable())
				m_thread.join();
		}

		// Called once the device exists with present_id and present_wait enabled. False keeps tracing off.
		bool start(VkDevice device) noexcept
		{
			bool started = false;
			return pbd::try_optional([&] { started = launch(device); }) && started;
		}

		bool launch(VkDevice device)
		{
			std::lock_guard lock(m_mutex);
			if (m_thread.joinable())
				return !m_stop && m_device == device;
			m_wait = reinterpret_cast<PFN_vkWaitForPresentKHR>(vkGetDeviceProcAddr(device, "vkWaitForPresentKHR"));
			fs::file output;
			if (!m_wait || !output.open(pbd::env::to_utf8(requested_path()), fs::write_new + fs::isfile))
				return false;
			const std::string header = "{\"type\":\"header\",\"schema\":1,\"clock\":\"steady_ns\"}\n";
			if (output.write_checked(header.data(), header.size()) != header.size())
			{
				std::fputs("PBD: present wait trace header write failed\n", stderr);
				return false;
			}
			m_device = device;
			m_thread = std::thread([this, output = std::move(output)]() mutable
				{
					run(output);
				});
			return true;
		}

		// The next present id for a swapchain; ids only grow, as VK_KHR_present_id requires per swapchain.
		u64 next_id()
		{
			std::lock_guard lock(m_mutex);
			return m_stop ? 0 : ++m_next_id;
		}

		void presented(VkSwapchainKHR swapchain, u64 id)
		{
			const u64 presented_ns = pbd::steady_ns();
			{
				std::lock_guard lock(m_mutex);
				if (m_stop || !m_thread.joinable() || m_frames.size() >= 64)
					return;
				if (!pbd::try_optional([&] { m_frames.push_back({swapchain, id, presented_ns}); }))
					m_stop = true;
			}
			m_wake.notify_all();
		}

		// Before a swapchain is destroyed: its queued frames are dropped and a wait on it ends first.
		void retire(VkSwapchainKHR swapchain)
		{
			std::unique_lock lock(m_mutex);
			std::erase_if(m_frames, [swapchain](const frame& f)
				{
					return f.swapchain == swapchain;
				});
			m_retiring = swapchain;
			m_wake.wait(lock, [this, swapchain]
				{
					return m_in_driver != swapchain;
				});
			m_retiring = VK_NULL_HANDLE;
		}
	};
#else
	constexpr bool requested()
	{
		return false;
	}

	struct tracer
	{
		static tracer get()
		{
			return {};
		}
		bool start(VkDevice)
		{
			return false;
		}
		u64 next_id()
		{
			return 0;
		}
		void presented(VkSwapchainKHR, u64)
		{
		}
		void retire(VkSwapchainKHR)
		{
		}
	};
#endif
} // namespace pbd::present_wait
