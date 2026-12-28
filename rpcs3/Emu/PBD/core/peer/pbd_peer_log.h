#pragma once

#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace pbd::peer_log
{
	using diagnostic_file = pbd::diagnostics::file;

	// stop() gives the worker this long for the final rows, then asks for the stalled write to be cancelled up to
	// max_cancels times, waiting as long again after each.
	inline constexpr std::chrono::milliseconds stop_wait{100};
	inline constexpr int max_cancels = 5;

	// The boundary owns write(); a disposable log worker owns drain(). Neither health nor game progress waits on disk.
	template <typename File, std::size_t Capacity = 4 * 1024 * 1024>
	class buffered_file
	{
		static_assert(Capacity > 0);
		// The queue and the file outlive this object when a stalled disk still holds the worker after stop().
		struct shared
		{
			File output;
			std::unique_ptr<std::array<char, Capacity>> bytes;
			alignas(64) std::atomic<std::uint64_t> written{0};
			alignas(64) std::atomic<std::uint64_t> read{0};
			std::atomic<bool> good{false};
			bool output_failed = false, failure_written = false;
			std::atomic<bool> stopping{false}, aborting{false};
			std::mutex done_mutex;
			std::condition_variable done_changed;
			bool done = false;

			bool drain() noexcept
			{
				if (!bytes)
					return true;
				if (output_failed)
					return false;
				try
				{
					const auto stop = written.load(std::memory_order_acquire);
					auto next = read.load(std::memory_order_relaxed);
					while (next < stop)
					{
						if (aborting.load(std::memory_order_acquire))
						{
							good.store(false, std::memory_order_release);
							return false;
						}
						const auto offset = static_cast<std::size_t>(next % Capacity);
						const auto size = std::min<std::uint64_t>(stop - next, Capacity - offset);
						if (output.write(bytes->data() + offset, size) != size)
						{
							good.store(false, std::memory_order_release);
							output_failed = true;
							return false;
						}
						next += size;
						read.store(next, std::memory_order_release);
					}
					if (!good.load(std::memory_order_acquire) && !failure_written && !aborting.load(std::memory_order_acquire))
					{
						failure_written = true;
						constexpr char failure[] = "\n{\"type\":\"peer_log_incomplete\"}\n";
						output.write(failure, sizeof(failure) - 1);
					}
				}
				catch (...)
				{
					good.store(false, std::memory_order_release);
					output_failed = true;
				}
				return good.load(std::memory_order_acquire);
			}
		};
		std::shared_ptr<shared> state = std::make_shared<shared>();
		std::thread worker;
		std::function<void(std::thread&)> cancel;

	public:
		buffered_file() = default;
		buffered_file(const buffered_file&) = delete;
		buffered_file& operator=(const buffered_file&) = delete;
		~buffered_file()
		{
			stop();
		}
		void start(std::function<void(std::thread&)> cancel_write = {})
		{
			if (worker.joinable())
				return;
			cancel = std::move(cancel_write);
			worker = std::thread([s = state]
				{
					for (;;)
					{
						s->drain();
						if (s->stopping.load(std::memory_order_acquire))
						{
							s->drain();
							break;
						}
						std::this_thread::sleep_for(std::chrono::milliseconds(5));
					}
					{
						std::lock_guard lock(s->done_mutex);
						s->done = true;
					}
					s->done_changed.notify_one();
				});
		}
		// Called only after the producer has stopped. Give final rows a short drain, then cancel stalled diagnostic I/O. A
		// worker the disk still holds after that is left behind, so a log never holds up the end of a session.
		void stop() noexcept
		{
			if (!worker.joinable())
				return;
			state->stopping.store(true, std::memory_order_release);
			const auto ended = [&]
			{
				std::unique_lock lock(state->done_mutex);
				return state->done_changed.wait_for(lock, stop_wait, [&]
					{
						return state->done;
					});
			};
			bool joined = ended();
			for (int attempt = 0; !joined && attempt < max_cancels; ++attempt)
			{
				state->aborting.store(true, std::memory_order_release);
				if (cancel)
					cancel(worker);
				joined = ended();
			}
			if (joined)
			{
				worker.join();
				return;
			}
			state->good.store(false, std::memory_order_release);
			worker.detach();
		}
		template <typename... Args>
		bool open(Args&&... args)
		{
			stop();
			state = std::make_shared<shared>();
			if (!state->output.open(std::forward<Args>(args)...))
				return false;
			state->bytes = std::make_unique<std::array<char, Capacity>>();
			state->good.store(true, std::memory_order_release);
			return true;
		}
		explicit operator bool() const noexcept
		{
			return state->good.load(std::memory_order_acquire);
		}
		std::size_t write(const void* source, std::size_t size) noexcept
		{
			auto& s = *state;
			if (!s.good.load(std::memory_order_acquire))
				return 0;
			const auto next = s.written.load(std::memory_order_relaxed);
			if (size > Capacity - (next - s.read.load(std::memory_order_acquire)))
			{
				s.good.store(false, std::memory_order_release);
				return 0;
			}
			const auto offset = static_cast<std::size_t>(next % Capacity);
			const auto first = std::min(size, Capacity - offset);
			if (first)
				std::memcpy(s.bytes->data() + offset, source, first);
			if (size > first)
				std::memcpy(s.bytes->data(), static_cast<const char*>(source) + first, size - first);
			s.written.store(next + size, std::memory_order_release);
			return size;
		}
		bool drain() noexcept
		{
			return state->drain();
		}
	};
} // namespace pbd::peer_log
