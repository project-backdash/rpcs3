#pragma once

#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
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
		using failure_notice = void (*)() noexcept;
		// The queue and the file outlive this object when a stalled disk still holds the worker after stop().
		struct shared
		{
			File output;
			std::unique_ptr<std::array<char, Capacity>> bytes;
			alignas(64) std::atomic<std::uint64_t> written{0};
			alignas(64) std::atomic<std::uint64_t> read{0};
			std::atomic<bool> good{false};
			bool output_failed = false, failure_written = false;
			// A trace has its own schema. Report a gap separately, even when the disk cannot take a marker.
			failure_notice incomplete = nullptr;
			std::atomic_flag notified{};

			void report_failure() noexcept
			{
				if (incomplete && !notified.test_and_set())
					incomplete();
			}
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
					// A producer failure closes the queue. Observe it before taking the final byte count so
					// a failure during a write leaves the next drain to finish the prefix and mark it.
					const bool complete = good.load(std::memory_order_acquire);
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
					if (!incomplete && !complete && !failure_written && !aborting.load(std::memory_order_acquire))
					{
						failure_written = true;
						constexpr char failure[] = "\n{\"type\":\"peer_log_incomplete\"}\n";
						output.write(failure, sizeof(failure) - 1);
					}
					return complete;
				}
				catch (...)
				{
					good.store(false, std::memory_order_release);
					output_failed = true;
					return false;
				}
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
		template <typename Launch = pbd::diagnostics::launch_worker>
		bool start(std::function<void(std::thread&)> cancel_write = {}, Launch launch = {}, failure_notice incomplete = nullptr) noexcept
		try
		{
			if (!*this)
				return false;
			if (worker.joinable())
				return true;
			state->incomplete = incomplete;
			cancel = std::move(cancel_write);
			worker = launch([s = state]
				{
					for (;;)
					{
						const bool stopping = s->stopping.load(std::memory_order_acquire);
						if (!s->drain())
						{
							s->report_failure();
							break;
						}
						if (stopping)
							break;
						std::this_thread::sleep_for(std::chrono::milliseconds(5));
					}
					{
						std::lock_guard lock(s->done_mutex);
						s->done = true;
					}
					s->done_changed.notify_one();
				});
			return true;
		}
		catch (...)
		{
			state->good.store(false, std::memory_order_release);
			state->output_failed = true;
			return false;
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
			state->report_failure();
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
		// Avoid formatting per-frame diagnostics after this log stops accepting rows.
		bool write_line(auto&& format) noexcept
		{
			if (!*this)
				return false;
			bool accepted = false;
			if (!pbd::try_optional([&]
					{
						const auto& text = format();
						// A sampled formatter can omit a row without constructing an empty string.
						if constexpr (requires { text.has_value(); })
							accepted = !text || write(text->data(), text->size()) == text->size();
						else
							accepted = text.empty() || write(text.data(), text.size()) == text.size();
					}))
				state->good.store(false, std::memory_order_release);
			return accepted;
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
			// Manual drains belong to fixtures that never launch the worker. A detached writer still owns its state.
			return !worker.joinable() && !state->stopping.load(std::memory_order_acquire) && state->drain();
		}
	};
} // namespace pbd::peer_log
