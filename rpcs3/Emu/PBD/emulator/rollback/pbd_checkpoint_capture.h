#pragma once

#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include "Emu/PBD/emulator/session/pbd_optional_worker.h"
#include "util/types.hpp"

#include <atomic>
#include <thread>
#include <vector>

namespace pbd::session_runtime
{
	// The pages that every checkpoint copies whole, and the threads that copy them: the caller and
	// PBD_TICK_CAPTURE_THREADS helpers, each its own share.
	class checkpoint_pages
	{
	public:
		checkpoint_pages() = default;
		checkpoint_pages(const checkpoint_pages&) = delete;
		checkpoint_pages& operator=(const checkpoint_pages&) = delete;
		~checkpoint_pages();

		// `addresses` in order, each once.
		template <typename Launch = pbd::diagnostics::launch_worker>
		void start(std::vector<u32> addresses, u32 helpers, Launch launch = {})
		{
			m_addresses = std::move(addresses);
			pbd::start_optional_worker([&]
				{
					m_threads.reserve(helpers);
					for (u32 k = 1; k <= helpers; ++k)
						m_threads.push_back(launch([this, k]
							{
								help(k);
							}));
				});
			// Helpers first read their share after copy publishes the first generation.
			share_out(shares());
		}

		const std::vector<u32>& addresses() const noexcept
		{
			return m_addresses;
		}
		bool empty() const noexcept
		{
			return m_addresses.empty();
		}
		u64 bytes() const noexcept
		{
			return m_addresses.size() * 4096ull;
		}
		u32 shares() const noexcept
		{
			return static_cast<u32>(m_threads.size()) + 1;
		}

		// Copies every page into `out`, in the order of the addresses, and waits for the helpers, so the game goes on only
		// after all of it. False when a page cannot be read.
		bool copy(u8* out) noexcept;

	private:
		// Neighbouring pages are one stream copy with non-temporal stores, so a capture does not evict the game's data.
		struct run
		{
			u32 address;
			u64 offset;
			u32 bytes;
		};

		void share_out(u32 count);
		static bool copy_share(const std::vector<run>& runs, u8* out) noexcept;
		void help(u32 share) noexcept;

		std::vector<u32> m_addresses;
		std::vector<std::vector<run>> m_shares = std::vector<std::vector<run>>(1); // The first is the caller's.
		std::vector<std::thread> m_threads;
		std::atomic<u32> m_generation{0}; // One more with every copy; the helpers wait for it.
		std::atomic<u32> m_done{0};
		std::atomic<bool> m_failed{false}, m_stop{false};
		std::atomic<u8*> m_destination{nullptr};
	};
} // namespace pbd::session_runtime
