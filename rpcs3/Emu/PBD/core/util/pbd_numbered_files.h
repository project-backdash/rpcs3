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
	// A file moved into place can stay with its writer for a moment on Windows, which denies it to the reader. A numbered file
	// is polled again then, and one denied for a second is a failure.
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
		void clear()
		{
			m_since.reset();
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
		result<std::string> poll(std::uint64_t next)
		{
			requested.store(next, std::memory_order_release);
			std::unique_lock lock(mutex, std::try_to_lock);
			return lock && serial == next ? text : result<std::string>{{}, "unavailable"};
		}
	};

	// One owner queues immutable envelopes; one writer publishes them in order. No filesystem call or writer lock
	// reaches the game callback. A failed serial poisons the stream, so no later result can overtake missing input.
	// With patience the writer first tries the same file again for that long, while the rows behind it wait their turn.
	// A row that may be lost comes with a stand-in, which takes its serial when the row cannot be written.
	template <std::size_t Capacity = 256, typename Value = std::string>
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
		std::atomic<bool> stopping{false};
		// Counts what an idle writer must look at again: every queued row, and the end.
		std::atomic<std::uint32_t> wake_count{0};
		// Set while the owner waits for the disk: it gets no patience.
		mutable std::atomic<bool> hurried{false};
		std::chrono::milliseconds patience;
		std::function<publication_result(std::uint64_t, const Value&)> publish;
		std::thread worker;

		void run() noexcept
		{
			try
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
						continue;
					}
					auto& row = rows[next % Capacity];
					auto result = publish(row.serial, row.value);
					if (!result.published && row.stand_in)
						result = publish(row.serial, *row.stand_in);
					for (const auto until = std::chrono::steady_clock::now() + patience;
						!result.published && !stopping.load() && !hurried.load() && std::chrono::steady_clock::now() < until;)
					{
						std::this_thread::sleep_for(std::chrono::milliseconds(10));
						result = publish(row.serial, row.value);
					}
					if (!result.published)
					{
						failure.store(result.error ? result.error : "event_publish_failed", std::memory_order_release);
						return;
					}
					completed.store(row.serial, std::memory_order_release);
					row.value = {};
					row.stand_in.reset();
					tail.store(next + 1, std::memory_order_release);
				}
			}
			catch (...)
			{
				failure.store("event_publish_failed", std::memory_order_release);
			}
		}
		void signal() noexcept
		{
			wake_count.fetch_add(1, std::memory_order_release);
			wake_count.notify_one();
		}

	public:
		explicit background_writer(std::function<publication_result(std::uint64_t, const Value&)> write,
			std::chrono::milliseconds retry_for = {})
			: patience(retry_for), publish(std::move(write)), worker([this]
																  {
																	  run();
																  })
		{
		}
		~background_writer()
		{
			stopping.store(true, std::memory_order_release);
			signal();
			worker.join();
		}
		const char* error() const noexcept
		{
			return failure.load(std::memory_order_acquire);
		}
		// `reserve`: places that this row leaves free for the rows that must follow.
		bool submit(std::uint64_t serial, Value value, std::size_t reserve = 0, std::optional<Value> stand_in = {})
		{
			const auto next = head.load(std::memory_order_relaxed);
			if (error() || next - tail.load(std::memory_order_acquire) >= Capacity - reserve)
				return false;
			rows[next % Capacity] = {serial, std::move(value), std::move(stand_in)};
			head.store(next + 1, std::memory_order_release);
			signal();
			return true;
		}
		// Only shutdown/output publication may wait. Queued acceptance is never a claim that the bytes are on disk.
		bool flush(std::uint64_t serial) const noexcept
		{
			hurried.store(true);
			while (completed.load(std::memory_order_acquire) < serial && !error())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			hurried.store(false);
			return !error();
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
		denied_read m_denied;
		std::unique_ptr<background_reader> m_background;

	public:
		// `background`: a thread of its own looks for the files, and next() returns what it found.
		explicit incoming_series(series files, bool background = false, std::size_t limit = pbd::json::max_file_bytes);
		// The file after the last one taken. "unavailable" while it is not there, and for up to a second while the other program
		// still holds it. The same file is returned until take().
		result<std::string> next(std::chrono::steady_clock::time_point now);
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

	public:
		// `background`: a thread of its own writes the files. Without it a file is on disk when send() returns.
		explicit outgoing_series(series files, bool background = false, std::chrono::milliseconds patience = {});
		// Gives `text` the next number. Null, or why it could not: then the number is still free. A background queue keeps
		// `reserve` places free behind it and writes `stand_in` under the number if `text` cannot be written.
		const char* send(std::string text, std::size_t reserve = 0, std::optional<std::string> stand_in = {});
		// Why a queued file could not be written, or null. No file follows a missing one.
		const char* error() const noexcept
		{
			return m_background ? m_background->error() : nullptr;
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
