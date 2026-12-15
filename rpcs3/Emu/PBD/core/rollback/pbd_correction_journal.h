#pragma once

#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>

// tick-correction.jsonl: the owner thread copies rows into a fixed ring and only a worker writes the disk, so a stalled
// write never holds a boundary. A row that does not fit is dropped whole and counted.
namespace pbd::correction_journal
{
	// The row kinds that drops are counted by.
	enum class kind : std::uint8_t
	{
		predicted_update,
		corrected_update,
		correction,
		correction_end,
		fault,
		host_timing,
		undo_policy,
	};
	inline constexpr std::size_t kind_count = 7;
	inline constexpr std::array<const char*, kind_count> kind_names{"predicted_update", "corrected_update", "correction", "correction_end",
		"fault", "host_timing", "undo_policy"};

	// About a minute of rows at the heaviest rate; a larger ring would page out between wraps and stall the owner's
	// next copy.
	inline constexpr std::size_t default_capacity = 1024 * 1024;

	// Worker write times above these are counted: 1 ms, 5 ms, one 60 Hz frame, 50 ms and 100 ms.
	inline constexpr std::array<std::uint64_t, 5> slow_write_ns{1'000'000, 5'000'000, 16'700'000, 50'000'000, 100'000'000};
	inline constexpr std::array<const char*, 5> slow_write_names{"1", "5", "16.7", "50", "100"};

	// The session end asks for the summary and waits this long for it before reporting the end.
	inline constexpr std::chrono::milliseconds end_wait{100};
	// Teardown waits this long for the final drain, then cancels a stalled write up to twice, waiting cancel_wait after
	// each, and then leaves a still stalled writer behind instead of holding the game's exit.
	inline constexpr std::chrono::milliseconds close_wait{100};
	inline constexpr std::chrono::milliseconds cancel_wait{50};

	struct totals
	{
		std::uint64_t rows_written = 0, bytes_written = 0, rows_dropped = 0, bytes_dropped = 0, rows_unwritten = 0;
		std::array<std::uint64_t, kind_count> dropped_by_kind{};
		std::uint64_t capacity = 0, high_water = 0, enqueue_max_ns = 0, write_max_ns = 0;
		std::array<std::uint64_t, slow_write_ns.size()> slow_writes{};
		bool write_failed = false;
	};

	// The closing row with every counter at its largest value is 880 bytes.
	inline constexpr std::size_t summary_row_capacity = 1024;

	// The closing row, formatted in place without allocating; drop counts use flat keys so no row type name appears
	// quoted in it.
	inline std::size_t format_summary_row(const totals& t, std::span<char, summary_row_capacity> out) noexcept
	{
		const auto n = [](std::uint64_t value)
		{
			return static_cast<unsigned long long>(value);
		};
		char* const text = out.data();
		const std::size_t capacity = out.size();
		int at = std::snprintf(text, capacity,
			"{\"type\":\"correction_journal_end\",\"rows_written\":%llu,\"bytes_written\":%llu,\"rows_dropped\":%llu,\"bytes_dropped\":%llu",
			n(t.rows_written), n(t.bytes_written), n(t.rows_dropped), n(t.bytes_dropped));
		for (std::size_t k = 0; k < kind_count; ++k)
			at += std::snprintf(text + at, capacity - static_cast<std::size_t>(at), ",\"dropped_%s\":%llu", kind_names[k], n(t.dropped_by_kind[k]));
		at += std::snprintf(text + at, capacity - static_cast<std::size_t>(at),
			",\"rows_unwritten\":%llu,\"queue_capacity_bytes\":%llu,\"queue_high_water_bytes\":%llu,\"owner_enqueue_max_ns\":%llu,\"worker_write_max_ns\":%llu,\"worker_writes_over_ms\":{",
			n(t.rows_unwritten), n(t.capacity), n(t.high_water), n(t.enqueue_max_ns), n(t.write_max_ns));
		for (std::size_t i = 0; i < slow_write_ns.size(); ++i)
			at += std::snprintf(text + at, capacity - static_cast<std::size_t>(at), "%s\"%s\":%llu", i ? "," : "", slow_write_names[i], n(t.slow_writes[i]));
		at += std::snprintf(text + at, capacity - static_cast<std::size_t>(at), "},\"write_failed\":%s}\n", t.write_failed ? "true" : "false");
		return static_cast<std::size_t>(at);
	}

	inline std::string summary_row(const totals& t)
	{
		std::array<char, summary_row_capacity> text;
		return std::string(text.data(), format_summary_row(t, text));
	}

	inline std::uint64_t count_rows(const char* bytes, std::size_t size) noexcept
	{
		return static_cast<std::uint64_t>(std::count(bytes, bytes + size, '\n'));
	}

	using os_file = pbd::diagnostics::file;

	// One producer at a time: the setup thread before play, then the owner thread, then teardown after the owner has
	// joined. finish() may run beside the producer; close() runs only after the last row.
	template <typename File = os_file, std::size_t Capacity = default_capacity>
	class sink
	{
		static_assert(Capacity > 0);
		using clock = std::chrono::steady_clock;

		// Owned jointly by the sink and its worker, so a worker left stalled in the OS at teardown never outlives its
		// queue or file.
		struct shared
		{
			File output;
			// Zeroed when the sink opens, so the owner's copies never take a first-touch page fault.
			std::array<char, Capacity> bytes{};
			alignas(64) std::atomic<std::uint64_t> written{0};
			alignas(64) std::atomic<std::uint64_t> read{0};
			// Producer counters. With one producer a load and a store replace a locked add.
			alignas(64) std::atomic<std::uint64_t> offered{0};
			std::atomic<std::uint64_t> bytes_dropped{0}, high_water{0}, enqueue_max_ns{0};
			std::array<std::atomic<std::uint64_t>, kind_count> dropped_by_kind{};
			std::atomic<bool> failed{false}, end{false}, stopping{false}, aborting{false};
			// Worker only.
			std::uint64_t rows_written = 0, bytes_written = 0, rows_unwritten = 0, write_max_ns = 0;
			std::array<std::uint64_t, slow_write_ns.size()> slow_writes{};
			bool line_open = false;
			// Under mutex.
			std::mutex mutex;
			std::condition_variable wake, changed;
			bool woken = false, exited = false, summarized = false;
			std::uint64_t summary_offered = 0;
		};
		std::shared_ptr<shared> state;
		std::atomic<bool> accepting{false};
		std::thread worker;
		std::function<void(std::thread&)> cancel;

		static void add(std::atomic<std::uint64_t>& counter, std::uint64_t value) noexcept
		{
			counter.store(counter.load(std::memory_order_relaxed) + value, std::memory_order_relaxed);
		}
		static void raise(std::atomic<std::uint64_t>& counter, std::uint64_t value) noexcept
		{
			if (value > counter.load(std::memory_order_relaxed))
				counter.store(value, std::memory_order_relaxed);
		}

		static std::size_t put(shared& s, const char* bytes, std::size_t size) noexcept
		{
			std::size_t done = 0;
			try
			{
				const auto begin = clock::now();
				done = s.output.write(bytes, size);
				const auto ns = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin).count());
				s.write_max_ns = std::max(s.write_max_ns, ns);
				for (std::size_t i = 0; i < slow_write_ns.size(); ++i)
					s.slow_writes[i] += ns > slow_write_ns[i];
			}
			catch (...)
			{
				done = 0;
			}
			done = std::min(done, size);
			if (done)
				s.line_open = bytes[done - 1] != '\n';
			return done;
		}

		static void drain(shared& s) noexcept
		{
			const auto stop = s.written.load(std::memory_order_acquire);
			auto next = s.read.load(std::memory_order_relaxed);
			while (next < stop && !s.aborting.load(std::memory_order_acquire))
			{
				const auto offset = static_cast<std::size_t>(next % Capacity);
				const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(stop - next, Capacity - offset));
				const char* bytes = s.bytes.data() + offset;
				std::size_t done = 0;
				if (!s.failed.load(std::memory_order_relaxed))
				{
					done = put(s, bytes, size);
					s.rows_written += count_rows(bytes, done);
					s.bytes_written += done;
					if (done != size)
						s.failed.store(true, std::memory_order_relaxed);
				}
				// After a failed write the queued rows are released unwritten, so the owner keeps dropping instead of filling.
				s.rows_unwritten += count_rows(bytes + done, size - done);
				next += size;
				s.read.store(next, std::memory_order_release);
			}
		}

		static void write_summary(shared& s) noexcept
		{
			if (s.aborting.load(std::memory_order_acquire))
				return;
			totals t;
			t.rows_written = s.rows_written;
			t.bytes_written = s.bytes_written;
			t.bytes_dropped = s.bytes_dropped.load(std::memory_order_relaxed);
			for (std::size_t k = 0; k < kind_count; ++k)
				t.rows_dropped += t.dropped_by_kind[k] = s.dropped_by_kind[k].load(std::memory_order_relaxed);
			t.rows_unwritten = s.rows_unwritten;
			t.capacity = Capacity;
			t.high_water = s.high_water.load(std::memory_order_relaxed);
			t.enqueue_max_ns = s.enqueue_max_ns.load(std::memory_order_relaxed);
			t.write_max_ns = s.write_max_ns;
			t.slow_writes = s.slow_writes;
			t.write_failed = s.failed.load(std::memory_order_relaxed);
			// A write cut short mid-row leaves an open line; the summary still starts a line of its own. Building the row
			// cannot fail, so a summary goes missing only through a failed write, which sets write_failed like a row's.
			std::array<char, 1 + summary_row_capacity> row;
			row[0] = '\n';
			const std::size_t length = 1 + format_summary_row(t, std::span(row).template subspan<1>());
			const std::size_t from = s.line_open ? 0 : 1;
			if (put(s, row.data() + from, length - from) != length - from)
				s.failed.store(true, std::memory_order_relaxed);
		}

		// Drains every few milliseconds. Once the end is asked for, each drain that leaves rows offered since the last
		// summary attempts a new one; failed output can leave it incomplete.
		static void run(const std::shared_ptr<shared>& s) noexcept
		{
			for (;;)
			{
				const bool stop = s->stopping.load(std::memory_order_acquire);
				const bool end = stop || s->end.load(std::memory_order_acquire);
				const auto offered = s->offered.load(std::memory_order_acquire);
				drain(*s);
				const bool summarize = end && (!s->summarized || offered != s->summary_offered);
				if (summarize)
					write_summary(*s);
				if (summarize || stop)
				{
					{
						std::lock_guard lock(s->mutex);
						if (summarize)
						{
							s->summarized = true;
							s->summary_offered = offered;
						}
						s->exited = stop;
					}
					s->changed.notify_all();
				}
				if (stop)
					return;
				std::unique_lock lock(s->mutex);
				s->wake.wait_for(lock, std::chrono::milliseconds(5), [&]
					{
						return s->woken;
					});
				s->woken = false;
			}
		}

		void wake_worker() noexcept
		{
			{
				std::lock_guard lock(state->mutex);
				state->woken = true;
			}
			state->wake.notify_one();
		}

	public:
		sink() = default;
		sink(const sink&) = delete;
		sink& operator=(const sink&) = delete;
		~sink()
		{
			close();
		}

		// Opens the file and its queue before play; start() then runs the worker.
		template <typename... Args>
		bool open(Args&&... args)
		{
			close();
			auto opened = std::make_shared<shared>();
			if (!opened->output.open(std::forward<Args>(args)...))
				return false;
			state = std::move(opened);
			accepting.store(true, std::memory_order_release);
			return true;
		}

		// cancel_write unblocks a write stalled in the OS (CancelSynchronousIo on Windows) when teardown has waited for it.
		void start(std::function<void(std::thread&)> cancel_write = {})
		{
			if (!state || worker.joinable())
				return;
			cancel = std::move(cancel_write);
			worker = std::thread([s = state]
				{
					run(s);
				});
		}

		explicit operator bool() const noexcept
		{
			return accepting.load(std::memory_order_acquire);
		}

		// Owner thread: copies the row and returns. It never waits, allocates or enters the OS; false = dropped and counted.
		bool write(kind type, const void* data, std::size_t size) noexcept
		{
			if (!accepting.load(std::memory_order_relaxed) || !size)
				return false;
			shared& s = *state;
			const auto begin = clock::now();
			const auto next = s.written.load(std::memory_order_relaxed);
			const auto queued = next - s.read.load(std::memory_order_acquire);
			const bool accepted = !s.failed.load(std::memory_order_relaxed) && size <= Capacity - queued;
			if (accepted)
			{
				const auto offset = static_cast<std::size_t>(next % Capacity);
				const auto first = std::min(size, Capacity - offset);
				std::memcpy(s.bytes.data() + offset, data, first);
				if (size > first)
					std::memcpy(s.bytes.data(), static_cast<const char*>(data) + first, size - first);
				s.written.store(next + size, std::memory_order_release);
				raise(s.high_water, queued + size);
			}
			else
			{
				add(s.dropped_by_kind[static_cast<std::size_t>(type)], std::max<std::uint64_t>(1, count_rows(static_cast<const char*>(data), size)));
				add(s.bytes_dropped, size);
			}
			s.offered.store(s.offered.load(std::memory_order_relaxed) + 1, std::memory_order_release);
			raise(s.enqueue_max_ns, static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - begin).count()));
			return accepted;
		}

		// Asks for the summary row and waits up to `limit` until it covers every row offered so far. The end of a session
		// calls this before it reports the end, so a host that ends the process then still finds the journal complete.
		bool finish(std::chrono::milliseconds limit = end_wait) noexcept
		{
			if (!state || !worker.joinable())
				return false;
			const auto target = state->offered.load(std::memory_order_acquire);
			state->end.store(true, std::memory_order_release);
			wake_worker();
			std::unique_lock lock(state->mutex);
			return state->changed.wait_for(lock, limit, [&]
				{
					return state->exited || (state->summarized && state->summary_offered >= target);
				});
		}

		// After the last producer: drains, writes the summary and closes the file, waiting a bounded time for a stalled disk.
		void close() noexcept
		{
			accepting.store(false, std::memory_order_release);
			if (!worker.joinable())
			{
				state.reset();
				return;
			}
			state->end.store(true, std::memory_order_release);
			state->stopping.store(true, std::memory_order_release);
			wake_worker();
			const auto exited = [&](std::chrono::milliseconds limit)
			{
				std::unique_lock lock(state->mutex);
				return state->changed.wait_for(lock, limit, [&]
					{
						return state->exited;
					});
			};
			bool joined = exited(close_wait);
			for (int attempt = 0; !joined && attempt < 2; ++attempt)
			{
				state->aborting.store(true, std::memory_order_release);
				if (cancel)
					cancel(worker);
				joined = exited(cancel_wait);
			}
			if (joined)
				worker.join();
			else
				worker.detach();
			state.reset();
		}
	};
} // namespace pbd::correction_journal
