#pragma once

#include "Emu/PBD/core/rollback/pbd_correction_records.h"
#include "Emu/PBD/core/session/pbd_diagnostic_file.h"

#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>

// The game copies each record into a fixed queue. The writer formats restores and replay windows,
// so the cost of printing the page lists stays off the game thread.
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
	std::size_t format_summary_row(const totals& t, std::span<char, summary_row_capacity> out) noexcept;
	std::string summary_row(const totals& t);
	std::uint64_t count_rows(const char* bytes, std::size_t size) noexcept;

	using os_file = pbd::diagnostics::file;

	// One producer at a time: the setup thread before play, then the owner thread, then teardown after the owner has
	// joined. finish() may run beside the producer; close() runs only after the last row.
	template <typename File = os_file, std::size_t Capacity = default_capacity, typename EnqueueClock = std::chrono::steady_clock>
	class sink
	{
		static_assert(Capacity > 0);
		using clock = std::chrono::steady_clock;

		// Owned jointly by the sink and its worker, so a worker left stalled in the OS at teardown never outlives its
		// queue or file.
		struct shared
		{
			File output;
			record_buffer<Capacity> buffer;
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
			bool woken = false, exited = false, summary_attempted = false, summary_written = false;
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

		static void write_text(shared& s, std::string_view text) noexcept
		{
			if (text.empty())
				return;
			const auto done = s.failed.load(std::memory_order_relaxed) ? 0 : put(s, text.data(), text.size());
			s.bytes_written += done;
			s.rows_written += count_rows(text.data(), done);
			if (done != text.size())
			{
				s.rows_unwritten += count_rows(text.data() + done, text.size() - done);
				s.failed.store(true, std::memory_order_relaxed);
			}
		}

		static void write_record(shared& s, encoding form, record_view bytes) noexcept
		{
			if (form == encoding::text)
			{
				write_text(s, bytes.first);
				write_text(s, bytes.second);
				return;
			}
			if (!s.failed.load(std::memory_order_relaxed))
			{
				try
				{
					if (form == encoding::window)
						write_text(s, window_line(bytes.read<window_record>()));
					else if (form == encoding::remap)
						write_text(s, remap_line(bytes.read<remap_record>()));
					else
						write_text(s, restore_line(bytes));
					return;
				}
				catch (...)
				{
					// A failed allocation has the same gap in the journal as a failed write.
					s.failed.store(true, std::memory_order_relaxed);
				}
			}
			s.rows_unwritten++;
		}

		static void drain(shared& s) noexcept
		{
			const auto stop = s.written.load(std::memory_order_acquire);
			auto next = s.read.load(std::memory_order_relaxed);
			while (next < stop && !s.aborting.load(std::memory_order_acquire))
			{
				const auto item = s.buffer.view(next, sizeof(header)).template read<header>();
				next += sizeof(header);
				write_record(s, item.form, s.buffer.view(next, item.length));
				next += item.length;
				s.read.store(next, std::memory_order_release);
			}
		}

		static bool write_summary(shared& s) noexcept
		{
			if (s.aborting.load(std::memory_order_acquire))
				return false;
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
			if (put(s, row.data() + from, length - from) == length - from)
				return true;
			s.failed.store(true, std::memory_order_relaxed);
			return false;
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
				const bool summarize = end && (!s->summary_attempted || offered != s->summary_offered);
				const bool complete = summarize && write_summary(*s);
				if (summarize || stop)
				{
					{
						std::lock_guard lock(s->mutex);
						if (summarize)
						{
							s->summary_attempted = true;
							s->summary_written = complete;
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

		// Owner thread: copies one record and returns. It never waits, allocates or enters the OS; false = dropped and counted.
		// Only the final release store exposes the record, so the writer never sees part of a page list.
		bool enqueue(kind type, encoding form, std::initializer_list<std::string_view> parts) noexcept
		{
			if (!accepting.load(std::memory_order_relaxed))
				return false;
			shared& s = *state;
			const auto begin = EnqueueClock::now();
			std::size_t size = 0;
			for (auto part : parts)
				size += part.size();
			const auto next = s.written.load(std::memory_order_relaxed);
			const auto queued = next - s.read.load(std::memory_order_acquire);
			const auto space = Capacity - queued;
			const bool accepted = !s.failed.load(std::memory_order_relaxed) &&
			                      space >= sizeof(header) && size <= space - sizeof(header);
			if (accepted)
			{
				const header item{form, static_cast<std::uint32_t>(size)};
				s.buffer.copy(next, bytes_of(item));
				auto end = next + sizeof(item);
				for (auto part : parts)
				{
					s.buffer.copy(end, part);
					end += part.size();
				}
				s.written.store(end, std::memory_order_release);
				raise(s.high_water, queued + end - next);
			}
			else
			{
				auto rows = std::uint64_t{1};
				if (form == encoding::text)
				{
					const auto line = *parts.begin();
					rows = std::max(rows, count_rows(line.data(), line.size()));
				}
				add(s.dropped_by_kind[static_cast<std::size_t>(type)], rows);
				add(s.bytes_dropped, size);
			}
			const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(EnqueueClock::now() - begin);
			raise(s.enqueue_max_ns, static_cast<std::uint64_t>(elapsed.count()));
			s.offered.store(s.offered.load(std::memory_order_relaxed) + 1, std::memory_order_release);
			return accepted;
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
		template <typename Launch = pbd::diagnostics::launch_worker>
		bool start(std::function<void(std::thread&)> cancel_write = {}, Launch launch = {}) noexcept
		try
		{
			if (!*this)
				return false;
			if (worker.joinable())
				return true;
			cancel = std::move(cancel_write);
			worker = launch([s = state]
				{
					run(s);
				});
			return true;
		}
		catch (...)
		{
			close();
			return false;
		}

		explicit operator bool() const noexcept
		{
			return accepting.load(std::memory_order_acquire);
		}

		// A measured row can borrow the owner's scratch string until enqueue copies it. If there are no
		// bytes to copy, count the lost row without inventing its size.
		bool write_line(kind type, auto&& format) noexcept
		{
			if (!*this)
				return false;
			bool accepted = false;
			if (state->failed.load(std::memory_order_relaxed) || !pbd::try_optional([&]
																	 {
																		 const auto& text = format();
																		 accepted = write(type, text.data(), text.size());
																	 }))
			{
				add(state->dropped_by_kind[static_cast<std::size_t>(type)], 1);
				state->offered.store(state->offered.load(std::memory_order_relaxed) + 1, std::memory_order_release);
			}
			return accepted;
		}

		bool write(kind type, const void* data, std::size_t size) noexcept
		{
			return size && enqueue(type, encoding::text, {{static_cast<const char*>(data), size}});
		}

		bool write(const window_record& row) noexcept
		{
			return enqueue(kind::correction_end, encoding::window, {bytes_of(row)});
		}

		bool write(const remap_record& row) noexcept
		{
			return enqueue(kind::fault, encoding::remap, {bytes_of(row)});
		}

		bool write(const restore_record& row, const restore_details& detail) noexcept
		{
			const std::string_view reason = detail.reason ? detail.reason : "";
			const std::string_view suspend = detail.suspend_skipped ? detail.suspend_skipped : "";
			const restore_lengths size{
				detail.reason != nullptr, detail.suspend_skipped != nullptr,
				reason.size(), suspend.size(), detail.busy.size(), detail.spans.size(),
				detail.undo.size(), detail.foreign.size()};
			return enqueue(kind::correction, encoding::restore,
				{bytes_of(row), bytes_of(size), reason, suspend, row_bytes(detail.busy), detail.spans,
					row_bytes(detail.undo), row_bytes(detail.foreign)});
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
						   return state->exited || (state->summary_attempted && state->summary_offered >= target);
					   }) &&
			       state->summary_written && state->summary_offered >= target;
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
