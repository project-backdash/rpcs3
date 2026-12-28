#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace pbd::clips
{
	// The renderer lends a completed, persistently mapped readback until the worker releases its lease.
	// One fence check can find several presented frames finished at once, so their copies queue in presentation order.
	class frame_copy
	{
	public:
		using delivery = std::function<void(std::vector<std::uint8_t>&&, unsigned, unsigned, unsigned, bool, std::uint64_t)>;
		// More than the renderer's frames in flight. A waiting job holds only a pointer into its mapped readback.
		static constexpr std::size_t capacity = 8;

	private:
		struct job
		{
			const void* pixels;
			unsigned pitch, width, height;
			bool bgra;
			std::uint64_t time_us;
			std::shared_ptr<std::atomic<bool>> lease;
			delivery deliver;
			std::function<void()> lost;
		};
		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::deque<job> m_jobs;
		std::thread m_worker;
		bool m_stop = false;

		// False when there is no memory for the copy.
		static bool copy(const job& from, std::vector<std::uint8_t>& bytes) noexcept
		{
			try
			{
				bytes.resize(static_cast<std::size_t>(from.pitch) * from.height);
				std::memcpy(bytes.data(), from.pixels, bytes.size());
				return true;
			}
			catch (...)
			{
				return false;
			}
		}
		// False when the clip could not take the frame. The game goes on without it.
		static bool deliver(const job& from, std::vector<std::uint8_t>&& bytes) noexcept
		{
			try
			{
				from.deliver(std::move(bytes), from.pitch, from.width, from.height, from.bgra, from.time_us);
				return true;
			}
			catch (...)
			{
				return false;
			}
		}
		void run()
		{
			while (true)
			{
				std::optional<job> next;
				{
					std::unique_lock lock(m_mutex);
					m_wake.wait(lock, [&]
						{
							return m_stop || !m_jobs.empty();
						});
					if (m_jobs.empty())
						return;
					next = std::move(m_jobs.front());
					m_jobs.pop_front();
				}
				std::vector<std::uint8_t> bytes;
				const bool copied = copy(*next, bytes);
				// From here on the renderer may fill the readback with a newer frame.
				next->lease->store(false, std::memory_order_release);
				if (!copied || !deliver(*next, std::move(bytes)))
					next->lost();
			}
		}

	public:
		~frame_copy()
		{
			stop();
		}
		void stop()
		{
			{
				std::lock_guard lock(m_mutex);
				m_stop = true;
			}
			m_wake.notify_one();
			if (m_worker.joinable())
				m_worker.join();
		}
		// `deliver` gets the frame's copy, or `lost` is called once: here when the frame is refused, otherwise by the worker. The
		// worker holds the lock only to take a job, never while copying, so the renderer thread waits at most for that.
		void offer(const void* pixels, unsigned pitch, unsigned width, unsigned height, bool bgra, std::uint64_t time_us,
			std::shared_ptr<std::atomic<bool>> lease, delivery deliver, std::function<void()> lost)
		{
			std::unique_lock lock(m_mutex);
			if (m_stop || m_jobs.size() >= capacity || !pixels || !width || !height || lease->load(std::memory_order_acquire))
			{
				lock.unlock();
				return lost();
			}
			if (!m_worker.joinable())
				m_worker = std::thread([this]
					{
						run();
					});
			lease->store(true, std::memory_order_release);
			m_jobs.push_back(job{pixels, pitch, width, height, bgra, time_us, std::move(lease), std::move(deliver), std::move(lost)});
			m_wake.notify_one();
		}
	};
} // namespace pbd::clips
