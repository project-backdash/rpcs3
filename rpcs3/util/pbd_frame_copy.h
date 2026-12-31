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

namespace pbd::frame_presentation
{
	// A present binary uses a quarter of the shared diagnostic category, including its stop marker.
	constexpr bool fits_present_image(std::uint32_t width, std::uint32_t height, std::uint64_t category_limit) noexcept
	{
		return width && height && width <= 4096 && height <= 4096 &&
		       std::uint64_t{width} * height * 4 + 128 <= category_limit / 4;
	}
} // namespace pbd::frame_presentation

namespace pbd::clips
{
	// Runs the part of an optional capture that allocates. False when it was refused: the picture is dropped and the flip goes on.
	inline bool submit_readback(auto submit)
	{
		try
		{
			return submit();
		}
		catch (const std::bad_alloc&)
		{
			return false;
		}
	}

	// Synchronous captures also need their CPU destination before recording any commands.
	template <class Readback>
	struct synchronous_readback
	{
		Readback pixels;
		const void* mapped = nullptr;
		std::vector<std::uint8_t> frame;

		bool prepare(const auto& device, std::size_t size)
		{
			frame.resize(size);
			if (!pixels.create(device, size))
				return false;
			mapped = pixels.map(size);
			return mapped != nullptr;
		}
		~synchronous_readback()
		{
			if (mapped)
				pixels.unmap();
		}
	};

	// The readbacks of clip frames, made on first use. A slot stays leased until the copy thread has taken its pixels, which
	// can be after its frame context comes round again.
	template <class Slot>
	class readback_ring
	{
		std::vector<std::unique_ptr<Slot>> m_slots;

	public:
		// A free slot that holds `width` x `height` pixels, or nullptr when every slot is lent or memory is refused. `store`
		// gives a slot its storage and says whether it could. Nothing is recorded here, so a refusal costs only this picture.
		template <class Store>
		Slot* prepare(std::size_t count, unsigned width, unsigned height, Store store)
		{
			Slot* ready = nullptr;
			submit_readback([&]
				{
					if (m_slots.size() < count)
						m_slots.resize(count);
					for (auto& item : m_slots)
					{
						if (!item)
							item = std::make_unique<Slot>();
						if (item->pending || item->copying->load(std::memory_order_acquire))
							continue;
						if (item->mapped && item->width == width && item->height == height)
							ready = item.get();
						else
						{
							item->release();
							if (store(*item) && item->mapped)
							{
								item->width = width;
								item->height = height;
								ready = item.get();
							}
							else
								item->release();
						}
						break;
					}
					return ready != nullptr;
				});
			return ready;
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

	// A slot whose storage could not be mapped owns nothing on the next frame.
	template <typename Release>
	bool keep_mapping(const void* mapped, Release release)
	{
		if (mapped)
			return true;
		release();
		return false;
	}

	enum class fence_status
	{
		pending,
		failed,
		ready
	};

	// A failed fence cannot protect its storage on a later read. Retire that slot and keep draining in order.
	template <typename Slots, typename Poll, typename Deliver, typename Lost>
	void resolve_readbacks(Slots& slots, Poll poll, Deliver deliver, Lost lost)
	{
		for (;;)
		{
			auto oldest = slots.end();
			for (auto it = slots.begin(); it != slots.end(); ++it)
			{
				if (*it && (*it)->ready && (oldest == slots.end() || (*it)->time_us < (*oldest)->time_us))
					oldest = it;
			}
			if (oldest == slots.end())
				return;

			auto& slot = **oldest;
			switch (poll(slot.ready))
			{
			case fence_status::pending:
				return;
			case fence_status::failed:
				oldest->reset();
				lost();
				break;
			case fence_status::ready:
				deliver(slot);
				slot.ready = nullptr;
				break;
			}
		}
	}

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
				{
					try
					{
						next->lost();
					}
					catch (...)
					{ // A failed notification cannot abandon other lent readbacks.
					}
				}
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
		template <class Deliver, class Lost>
		void offer(const void* pixels, unsigned pitch, unsigned width, unsigned height, bool bgra, std::uint64_t time_us,
			const std::shared_ptr<std::atomic<bool>>& lease, const Deliver& deliver, const Lost& lost,
			std::thread (*start)(frame_copy&) = nullptr)
		{
			std::unique_lock lock(m_mutex);
			if (m_stop || m_jobs.size() >= capacity || !pixels || !width || !height || lease->load(std::memory_order_acquire))
			{
				lock.unlock();
				return lost();
			}
			try
			{
				if (!m_worker.joinable())
					m_worker = start ? start(*this) : std::thread(&frame_copy::run, this);
				// The renderer keeps the lease until the queue owns the job, including both callbacks.
				m_jobs.push_back(job{pixels, pitch, width, height, bgra, time_us, lease, deliver, lost});
			}
			catch (...)
			{
				lock.unlock();
				return lost();
			}
			lease->store(true, std::memory_order_release);
			m_wake.notify_one();
		}
	};
} // namespace pbd::clips
