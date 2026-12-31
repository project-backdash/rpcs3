#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>

namespace pbd
{
	// A value the owner thread publishes and an overlay reads on the render thread. The revision moves only when the value or
	// its emulation changes, so the overlay rebuilds its draw list at most once per change.
	template <typename T>
	class drawn_value
	{
		mutable std::mutex m_mutex;
		T m_value;
		std::atomic<std::uint64_t> m_revision{0};

	public:
		void publish(std::uint64_t generation, T value)
		{
			value.generation = generation;
			std::lock_guard lock(m_mutex);
			if (m_value == value)
				return;
			m_value = std::move(value);
			m_revision.fetch_add(1, std::memory_order_release);
		}
		std::uint64_t revision() const noexcept
		{
			return m_revision.load(std::memory_order_acquire);
		}
		// The callback holds this object's lock. It must neither reenter the object nor retain a reference to its value.
		// What `from` takes out of the value, without a copy of the rest.
		template <typename Take>
		auto read(Take&& from) const
		{
			std::lock_guard lock(m_mutex);
			return from(m_value);
		}
		T load() const
		{
			return read([](const T& value)
				{
					return value;
				});
		}
	};
} // namespace pbd
