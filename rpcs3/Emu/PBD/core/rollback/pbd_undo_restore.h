#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace pbd::undo_restore
{
	// The fault handler releases one protected guest page after saving its bytes. A larger host page
	// would expose neighbours that the journal has yet to save.
	inline constexpr std::uint32_t page_bytes = 4096;
	constexpr bool supports_page_protection(long host_page_bytes) noexcept
	{
		return host_page_bytes == static_cast<long>(page_bytes);
	}

	// Once caught up, the writer goes straight to the rewind request. A busy disk can then refuse a restore
	// before the first guest write instead of leaving the guest half restored.
	class writer_pause
	{
		static constexpr std::uint64_t running = std::uint64_t{1} << 32, parked = running + 1;
		std::atomic<std::uint64_t> target{running};

	public:
		void request(std::uint32_t published) noexcept
		{
			target.store(published, std::memory_order_release);
		}

		bool ready() const noexcept
		{
			return target.load(std::memory_order_acquire) == parked;
		}

		void release() noexcept
		{
			target.store(running, std::memory_order_release);
			target.notify_one();
		}

		void pause_if_drained(std::uint32_t written) noexcept
		{
			if (target.load(std::memory_order_relaxed) != written)
				return;
			std::uint64_t expected = written;
			if (target.compare_exchange_strong(expected, parked))
				target.wait(parked, std::memory_order_acquire);
		}
	};

	template <typename Acknowledge, typename Write>
	bool publish_rewind(bool disposable, Acknowledge acknowledge, Write write)
	{
		if (disposable)
			acknowledge();
		const bool written = write();
		if (written && !disposable)
			acknowledge();
		return written;
	}

	// A refusal before the first write attempt leaves the current boundary usable. Once the journal starts, even a
	// failed write may have changed memory. The game and host may no longer be at the same tick.
	template <typename Steps>
	bool restore_anchor(Steps& steps)
	{
		// A moment that is gone is refused at once. Other threads of the game run during the wait, so the check is made again
		// after it, and the plan only then.
		if (!steps.check_anchor() || !steps.wait_restore_ready() || !steps.check_anchor() || !steps.plan_journal())
			return false;
		if (!steps.restore_memory())
		{
			if (steps.restored.started)
				steps.stop_failed_restore();
			return false;
		}
		if (!steps.restore_host_state() || !steps.rewind_record_writer() || !steps.discard_future_history())
		{
			steps.stop_failed_restore();
			return false;
		}
		steps.resume_input_capture();
		steps.start_restore_bridge();
		return true;
	}

	// A restore's wait for guest locks. Each row of a sample is one busy lock: its address or id, its owner and its
	// waiters. An online restore goes ahead when the wait runs out, and does not wait again while the same locks stay busy.
	// Once a restore has seen them free, the next one waits again.
	template <std::size_t Capacity>
	struct lock_wait
	{
		struct sample
		{
			std::array<std::array<std::uint32_t, 3>, Capacity> rows{};
			std::size_t count = 0;

			auto items() const noexcept
			{
				return std::span{rows}.first(count);
			}

			bool operator==(const sample& other) const noexcept
			{
				return std::ranges::equal(items(), other.items());
			}
		};

		sample busy{};
		std::uint64_t wait_ns = 0;
		bool free = false;
		bool forced = false;

		void observe(bool all_free) noexcept
		{
			free = all_free;
			if (free)
				last_forced.reset();
		}

		std::chrono::milliseconds limit(bool online) const noexcept
		{
			return std::chrono::milliseconds(online && last_forced == busy ? 0 : 30);
		}

		void force_restore() noexcept
		{
			forced = true;
			last_forced = busy;
		}

	private:
		// The locks the latest restore went ahead of. Empty before one has, so a first report that names no lock still waits.
		std::optional<sample> last_forced;
	};

	struct source
	{
		std::uint32_t journal = 0, address = 0;
		std::size_t slot = 0;
	};

	// Append journals oldest first, then write the selected sources in reverse to preserve the final-write order
	// of a full newest-to-oldest rewind. The caller's page writer applies exclusions.
	class plan
	{
		std::array<std::uint64_t, 16384> seen{};
		std::vector<source> selected;
		std::size_t available = 0;

	public:
		// Room for every page of a correction's journals. The plan keeps its storage from one correction to the next.
		void reserve(std::size_t pages)
		{
			selected.reserve(pages);
		}

		void clear() noexcept
		{
			for (const auto& copy : selected)
				seen[copy.address >> 18] &= ~(std::uint64_t{1} << ((copy.address >> 12) & 63));
			selected.clear();
			available = 0;
		}

		bool append(std::uint32_t journal, std::span<const std::uint32_t> pages)
		{
			for (const auto page : pages)
				if (page & (page_bytes - 1))
					return false;
			available += pages.size();
			for (std::size_t slot = 0; slot < pages.size(); ++slot)
			{
				const auto page = pages[slot];
				auto& word = seen[page >> 18];
				const auto bit = std::uint64_t{1} << ((page >> 12) & 63);
				if (!(word & bit))
				{
					selected.push_back({journal, page, slot});
					word |= bit;
				}
			}
			return true;
		}

		std::span<const source> copies() const noexcept
		{
			return selected;
		}
		std::size_t candidates() const noexcept
		{
			return available;
		}
	};
} // namespace pbd::undo_restore
