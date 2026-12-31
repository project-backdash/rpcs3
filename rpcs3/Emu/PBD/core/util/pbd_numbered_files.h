#pragma once

#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

// A channel between the launcher and a game is one folder with a series of numbered files in each direction. A file appears
// under its name only when it is complete, never changes afterwards, and is read in the order of its number. In a match a
// thread of its own waits for the disk; a watched game reads its files in the game's thread.
namespace pbd::numbered_files
{
	using pbd::json::result;

	struct publication_result
	{
		bool published = false, retryable = false;
		const char* error = "event_publish_failed";
	};
	// A brief sharing denial must not replay an applied command. Retry its exact bytes within one frame's host budget.
	template <typename Attempt, typename Pause, typename Now>
	publication_result retry_publication(Attempt attempt, Pause pause, Now now)
	{
		const auto deadline = now() + std::chrono::milliseconds(16);
		for (;;)
		{
			const auto result = attempt();
			if (result.published || !result.retryable || now() >= deadline)
				return result;
			pause();
		}
	}
	// Another program can hold a file for a moment on Windows, which denies it to the reader. A setup step is tried again
	// for a second then.
	class denied_read
	{
		std::optional<std::chrono::steady_clock::time_point> m_since;

	public:
		// Whether this denial, seen at `now`, has lasted for a second.
		bool lasts(std::chrono::steady_clock::time_point now)
		{
			if (!m_since)
				m_since = now;
			return now - *m_since >= std::chrono::seconds(1);
		}
	};

	// Read only the requested immutable serial. The game validates the cached bytes and advances after applying it.
	// The other program writes a file and gives no signal, so this thread looks for it.
	class background_reader
	{
		std::function<result<std::string>(std::uint64_t)> read;
		std::atomic<std::uint64_t> requested{1};
		std::atomic<bool> stopping{false};
		std::mutex mutex;
		std::uint64_t serial = 0;
		result<std::string> text{{}, "unavailable"};
		std::thread worker;

		void run() noexcept;

	public:
		explicit background_reader(std::function<result<std::string>(std::uint64_t)> source)
			: read(std::move(source)), worker([this]
										   {
											   run();
										   })
		{
		}
		~background_reader()
		{
			stopping.store(true, std::memory_order_release);
			worker.join();
		}
		// "pending" until the thread has looked for this number, or while it is storing what it found.
		result<std::string> poll(std::uint64_t next)
		{
			requested.store(next, std::memory_order_release);
			std::unique_lock lock(mutex, std::try_to_lock);
			return lock && serial == next ? text : result<std::string>{{}, "pending"};
		}
	};

	struct publication_clock : std::chrono::steady_clock
	{
		static void pause(std::chrono::milliseconds interval)
		{
			std::this_thread::sleep_for(interval);
		}
	};

	// The launcher can end the process two seconds after STOP. Share this much of that time across all pending rows.
	inline constexpr std::chrono::milliseconds final_grace{250};
	// Set events keep their place for the lifetime of the writer, even after a failed final drain.
	inline constexpr auto until_stop = std::chrono::milliseconds::max();

	// One owner queues immutable envelopes. During play a worker publishes them in order so no filesystem call
	// reaches the game callback. A watcher without a worker polls instead. No result can overtake a failed serial.
	// With patience the writer first tries the same file again for that long, while the rows behind it wait their turn.
	// A row that may be lost comes with a stand-in, which takes its serial when the row cannot be written.
	template <std::size_t Capacity = 256, typename Value = std::string, typename Clock = publication_clock>
	class background_writer
	{
		struct item
		{
			std::uint64_t serial = 0;
			Value value;
			std::optional<Value> stand_in;
		};
		std::array<item, Capacity> rows;
		std::atomic<std::uint64_t> head{0}, tail{0}, completed{0};
		std::atomic<const char*> failure{nullptr};
		std::atomic<bool> blocked{false};
		std::atomic<bool> stopping{false};
		// Counts what an idle writer must look at again: every queued row, and the end.
		std::atomic<std::uint32_t> wake_count{0};
		using time_point = std::chrono::steady_clock::time_point;
		mutable std::atomic<time_point> flush_until{time_point::max()};
		std::chrono::milliseconds patience;
		std::function<publication_result(std::uint64_t, const Value&)> publish;
		std::optional<time_point> retry_until;
		std::thread worker;

		// One attempt at the head, by the worker or by a watcher polling its own reports. A denial keeps the
		// same bytes and deadline. Return control between attempts so that a watcher can still answer Stop.
		bool publish_head(std::uint64_t next) noexcept
		{
			try
			{
				auto& row = rows[next % Capacity];
				auto result = publish(row.serial, row.value);
				if (!result.published && row.stand_in)
				{
					// Spend the stand-in's first attempt on the original inputs after a sharing denial.
					if (result.retryable && !retry_until && !retrying())
						result = publish(row.serial, row.value);
					// With patience a denial is waited out below. The stand-in is for a row that cannot be written.
					if (!result.published && (!result.retryable || patience == patience.zero()))
						result = publish(row.serial, *row.stand_in);
				}
				if (!result.published)
				{
					if (patience == until_stop)
					{
						blocked.store(true, std::memory_order_release);
						return false;
					}
					const auto now = Clock::now();
					if (!retry_until)
						retry_until = now + patience;
					if (stopping.load() || now >= *retry_until || now >= flush_until.load())
						failure.store(result.error ? result.error : "event_publish_failed", std::memory_order_release);
					return false;
				}
				retry_until.reset();
				blocked.store(false, std::memory_order_release);
				completed.store(row.serial, std::memory_order_release);
				row.value = {};
				row.stand_in.reset();
				tail.store(next + 1, std::memory_order_release);
				return true;
			}
			catch (...)
			{
				if (patience == until_stop)
					blocked.store(true, std::memory_order_release);
				else
					failure.store("event_publish_failed", std::memory_order_release);
				return false;
			}
		}

		void run() noexcept
		{
			for (;;)
			{
				// Read before the queue: a row that arrives after the check below changes it, and the wait returns at once.
				const auto seen = wake_count.load(std::memory_order_acquire);
				const auto next = tail.load(std::memory_order_relaxed);
				if (next == head.load(std::memory_order_acquire))
				{
					if (stopping.load(std::memory_order_acquire) && next == head.load(std::memory_order_acquire))
						return;
					wake_count.wait(seen, std::memory_order_acquire);
				}
				else if (!publish_head(next))
				{
					if (error() || stopping.load(std::memory_order_acquire))
						return;
					Clock::pause(std::chrono::milliseconds(10));
				}
			}
		}
		void signal() noexcept
		{
			wake_count.fetch_add(1, std::memory_order_release);
			wake_count.notify_one();
		}

	public:
		explicit background_writer(std::function<publication_result(std::uint64_t, const Value&)> write,
			std::chrono::milliseconds retry_for = {}, bool threaded = true)
			: patience(retry_for), publish(std::move(write))
		{
			if (threaded)
				worker = std::thread([this]
					{
						run();
					});
		}
		// Optional output only. The caller's last handle asks the worker to drain. Its own reference
		// keeps the queue and destination alive through the final close, even after a refused submission.
		template <typename Owner, typename Finish>
		[[nodiscard]] std::shared_ptr<Owner> start_owned(const std::shared_ptr<Owner>& owner, Finish finish)
		{
			worker = std::thread([this, owner, finish = std::move(finish)]
				{
					run();
					finish(*owner);
				});
			return {owner.get(), [this, owner](Owner*)
				{
					stopping.store(true, std::memory_order_release);
					signal();
					worker.detach();
				}};
		}
		~background_writer()
		{
			if (worker.joinable())
			{
				stopping.store(true, std::memory_order_release);
				signal();
				worker.join();
			}
			if (patience == until_stop)
			{
				// One last pass in order if the folder came back after the owner's last poll.
				while (tail.load() != head.load() && publish_head(tail.load()))
				{
				}
			}
		}
		bool retrying() const noexcept
		{
			return blocked.load(std::memory_order_acquire);
		}
		bool published(std::uint64_t serial) const noexcept
		{
			return completed.load(std::memory_order_acquire) >= serial;
		}
		// In the absence of a worker the owner gives a pending serial one turn per poll.
		void poll() noexcept
		{
			if (worker.joinable() || error())
				return;
			const auto next = tail.load(std::memory_order_relaxed);
			if (next != head.load(std::memory_order_acquire))
				publish_head(next);
		}
		const char* error() const noexcept
		{
			return failure.load(std::memory_order_acquire);
		}
		// One producer owns head. While it considers a batch the writer can only free more space.
		std::size_t available() const noexcept
		{
			return Capacity - static_cast<std::size_t>(head.load(std::memory_order_relaxed) - tail.load(std::memory_order_acquire));
		}
		// `reserve`: places that this row leaves free for the rows that must follow.
		bool submit(std::uint64_t serial, Value value, std::size_t reserve = 0, std::optional<Value> stand_in = {})
		{
			const auto next = head.load(std::memory_order_relaxed);
			if (error() || reserve >= Capacity || next - tail.load(std::memory_order_acquire) >= Capacity - reserve)
				return false;
			rows[next % Capacity] = {serial, std::move(value), std::move(stand_in)};
			head.store(next + 1, std::memory_order_release);
			if (worker.joinable())
				signal();
			else if (!retry_until && !retrying())
				poll();
			return true;
		}
		// Only shutdown/output publication may wait. Queued acceptance is never a claim that the bytes are on disk.
		bool flush(std::uint64_t serial) noexcept
		{
			const auto deadline = Clock::now() + final_grace;
			flush_until.store(deadline);
			while (!published(serial) && !error())
			{
				// Limit the caller's wait, without expiring the worker or discarding its head.
				if (patience == until_stop && Clock::now() >= deadline)
					break;
				if (worker.joinable())
					Clock::pause(std::chrono::milliseconds(1));
				else if (!publish_head(tail.load(std::memory_order_relaxed)) && !error())
					Clock::pause(std::chrono::milliseconds(10));
			}
			flush_until.store(time_point::max());
			return !error() && published(serial);
		}
	};

	// The files "<name>-1<extension>", "<name>-2<extension>" and so on of one folder.
	class series
	{
		std::filesystem::path m_folder;
		std::string m_name, m_extension;

	public:
		series(std::filesystem::path folder, std::string name, std::string extension = ".json")
			: m_folder(std::move(folder)), m_name(std::move(name)), m_extension(std::move(extension))
		{
		}
		// "unavailable" while the file is not there, "read_failed" when it cannot be opened, "file_too_large" above `limit`.
		result<std::string> read(std::uint64_t serial, std::size_t limit) const;
		// A file that is there already is never replaced.
		publication_result publish(std::uint64_t serial, const std::string& text) const;
	};

	// The files the other program writes, one after the other.
	class incoming_series
	{
		series m_files;
		std::size_t m_limit;
		std::uint64_t m_taken = 0;
		std::unique_ptr<background_reader> m_background;

	public:
		// `background`: a thread of its own looks for the files, and next() returns what it found.
		explicit incoming_series(series files, bool background = false, std::size_t limit = pbd::json::max_file_bytes);
		// The file after the last one taken. "unavailable" while it is not there or another program holds it: how long that may
		// last is for the caller, which also waits for a file not written yet. The same file is returned until take().
		result<std::string> next();
		void take() noexcept
		{
			++m_taken;
		}
		std::uint64_t taken() const noexcept
		{
			return m_taken;
		}
	};

	// The files that may wait for the disk. All the input before a fight can go out at once (lobby_set::driver).
	inline constexpr std::size_t queued_files = 1280;
	// Places of those that the files which may be left out keep free for the ones that must go out.
	inline constexpr std::size_t reserved_files = 64;

	// The files this program writes, one after the other.
	class outgoing_series
	{
		series m_files;
		std::uint64_t m_sent = 0;
		std::unique_ptr<background_writer<queued_files>> m_background;
		void start_writer(std::chrono::milliseconds patience, bool threaded);

	public:
		enum class delivery
		{
			immediate,
			threaded,
			polled
		};
		outgoing_series(series files, delivery mode, std::chrono::milliseconds patience);
		// With no queue a file is on disk when send() returns, unless retention was requested.
		explicit outgoing_series(series files, bool background = false, std::chrono::milliseconds patience = {})
			: outgoing_series(std::move(files), background ? delivery::threaded : delivery::immediate, patience) {}
		void poll() noexcept
		{
			if (m_background)
				m_background->poll();
		}
		// Gives `text` the next number. Null, or why it could not: then the number is still free. A background queue keeps
		// `reserve` places free behind it and writes `stand_in` under the number if `text` cannot be written.
		// When an immediate write fails, retain keeps it in a polled queue instead of losing it.
		const char* send(std::string text, std::size_t reserve = 0, std::optional<std::string> stand_in = {}, bool retain = false);
		bool retrying() const noexcept
		{
			return m_background && m_background->retrying();
		}
		bool published(std::uint64_t serial) const noexcept
		{
			return m_background ? m_background->published(serial) : serial <= m_sent;
		}
		// Why a queued file could not be written, or null. No file follows a missing one.
		const char* error() const noexcept
		{
			return m_background ? m_background->error() : nullptr;
		}
		std::size_t available() const noexcept
		{
			return m_background ? m_background->available() : queued_files;
		}
		// Waits until every file is on disk. False when one could not be written.
		bool flush() const noexcept
		{
			return !m_background || m_background->flush(m_sent);
		}
		std::uint64_t sent() const noexcept
		{
			return m_sent;
		}
	};
} // namespace pbd::numbered_files
