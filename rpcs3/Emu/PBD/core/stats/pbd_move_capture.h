#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <string>
#include <string_view>
#include <vector>

// The rows of confirmed ticks, handed from the game thread to one writer thread.
//
// A rollback session executes a tick, may later restore the state at the start of an earlier tick and execute that
// tick and the ones after it again with corrected inputs, and finally confirms ticks once both players' inputs for them
// are known. A row is taken when the tick after it starts, and stamped with its tick. When the session restores the
// start of a tick, every unconfirmed row of that tick and later is dropped, since its execution is being replaced. Rows
// below the confirmed tick are final and become readable by the writer. The writer sees only the last execution of
// each confirmed tick, once if its row was complete and never if it was unreadable.
//
// The game thread only copies into preallocated slots and moves indices; it never allocates, locks or waits.
namespace pbd::move_capture
{
	using u32 = std::uint32_t;

	inline constexpr u32 tick_word = 1;

	// The file a session's rows go to: its id, which only letters, digits, '-' and '_' may spell, and .rows.
	inline bool valid_id(std::string_view session_id) noexcept
	{
		if (session_id.empty() || session_id.size() > 64)
			return false;
		for (const char c : session_id)
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
				return false;
		return true;
	}

	inline std::optional<std::string> trace_name(std::string_view session_id)
	{
		if (!valid_id(session_id))
			return std::nullopt;
		return std::string(session_id) + ".rows";
	}

	// Whether a session records from its start, under `reader_name`. Only the replay reader names one, for a saved game it
	// plays back whole. A lobby set starts its own recording when its channel is bound; a game held for a set or a watch,
	// and a watch, never record from the start, named or not; Practice, offline Versus, Arcade and a replay a player plays
	// back are never named.
	inline bool records_from_start(std::string_view reader_name, bool watch, bool held_or_set)
	{
		return !watch && !held_or_set && valid_id(reader_name);
	}

	// The writer owns the sink through its final report. Retirement only signals it, even if
	// opening the file or closing an earlier session is still blocked in the filesystem. A writer that gives up on its own
	// tells the sink first, so that its producer stops reading rows that nothing will take.
	template <typename Sink>
	void start_writer(std::shared_ptr<Sink> sink)
	{
		std::thread([sink]
			{
				try
				{
					if (!sink->open())
					{
						sink->abandon();
						return sink->close(true);
					}
					const auto stop = sink->stopping.get_token();
					std::condition_variable_any wake;
					std::mutex mutex;
					std::unique_lock lock(mutex);
					while (!stop.stop_requested())
					{
						wake.wait_for(lock, stop, std::chrono::milliseconds(100), []
							{
								return false;
							});
						if (!stop.stop_requested())
							sink->drain();
					}
					sink->drain();
				}
				catch (...)
				{
					sink->abandon();
					return sink->close(true);
				}
				sink->close(false);
			})
			.detach();
	}

	// Records of any fixed size whose word `tick_word` is the tick that produced them.
	template <typename Record>
	class basic_ring
	{
	public:
		// `capacity` must be a power of two.
		explicit basic_ring(std::size_t capacity)
			: m_slots(std::make_unique<Record[]>(capacity)), m_mask(capacity - 1)
		{
		}

		// Game thread: drops the unconfirmed records of `tick` and later. Returns false when `tick` is confirmed, which a
		// correction never reaches; the capture is then lost.
		bool rewind(u32 tick) noexcept
		{
			if (tick < m_confirmed.load(std::memory_order_relaxed))
			{
				m_lost.store(true, std::memory_order_relaxed);
				return false;
			}
			while (m_head > m_open && slot(m_head - 1)[tick_word] >= tick)
				--m_head;
			return true;
		}

		// Game thread: keep only complete records. A missing tick leaves a gap in the tick numbers, so a reader can
		// refuse just the game that spans it. Returns false when the writer has fallen a whole ring behind.
		template <typename Sample>
		bool append(Sample&& sample, u32 tick)
		{
			if (m_head - m_taken.load(std::memory_order_acquire) > m_mask)
			{
				m_lost.store(true, std::memory_order_relaxed);
				return false;
			}
			if (const std::optional<Record> record = sample(tick))
				slot(m_head++) = *record;
			return true;
		}

		// Game thread: every tick below `through` is confirmed.
		void confirm(u32 through) noexcept
		{
			if (through <= m_confirmed.load(std::memory_order_relaxed))
				return;
			while (m_open < m_head && slot(m_open)[tick_word] < through)
				++m_open;
			// Ready first: a reader that sees `through` also sees every record below it.
			m_ready.store(m_open, std::memory_order_release);
			m_confirmed.store(through, std::memory_order_release);
		}

		// Writer thread: copies up to `count` confirmed records not taken before, oldest first.
		std::size_t drain(Record* out, std::size_t count) noexcept
		{
			const std::size_t taken = m_taken.load(std::memory_order_relaxed);
			const std::size_t ready = m_ready.load(std::memory_order_acquire);
			const std::size_t n = std::min(count, ready - taken);
			for (std::size_t i = 0; i < n; ++i)
				out[i] = slot(taken + i);
			m_taken.store(taken + n, std::memory_order_release);
			return n;
		}

		// The tick below which every record has been made ready; any thread.
		u32 confirmed() const noexcept
		{
			return m_confirmed.load(std::memory_order_acquire);
		}

		bool lost() const noexcept
		{
			return m_lost.load(std::memory_order_relaxed);
		}

		void lose() noexcept
		{
			m_lost.store(true, std::memory_order_relaxed);
		}

	private:
		Record& slot(std::size_t index) noexcept
		{
			return m_slots[index & m_mask];
		}

		std::unique_ptr<Record[]> m_slots;
		std::size_t m_mask;
		// Game thread only.
		std::size_t m_head = 0; // next free slot
		std::size_t m_open = 0; // first record not yet confirmed
		// Shared.
		std::atomic<std::size_t> m_ready{0}; // records before it are confirmed
		std::atomic<std::size_t> m_taken{0}; // records before it are copied out
		std::atomic<u32> m_confirmed{0};
		std::atomic<bool> m_lost{false};
	};

	// The game-thread side of a capture: the tick being executed and the rows of the ticks that have run. A tick has
	// several session callbacks; the first one of a later tick means the tick before it has run, so its row is taken
	// then. An earlier tick means the session went back to its start. A row is made ready once its tick is confirmed and
	// the tick after it has started. Confirmation advances even when the sample failed and there is no row to publish.
	template <typename Row>
	class recorder
	{
	public:
		explicit recorder(std::size_t capacity)
			: m_rows(capacity)
		{
		}

		// A session callback of `tick`; `sample(previous tick)` reads the row of the tick that has just run.
		template <typename Sample>
		void boundary(u32 tick, Sample&& sample)
		{
			if (m_abandoned.load(std::memory_order_relaxed))
				return;
			if (m_started && tick < m_tick)
				return restored(tick);
			if (m_started && tick > m_tick)
				m_rows.append(sample, m_tick);
			m_started = true;
			m_tick = tick;
			m_rows.confirm(std::min(m_confirmed, m_tick));
		}

		// The session restored the state at the start of `tick` and executes it again, with corrected inputs.
		void restored(u32 tick) noexcept
		{
			if (!m_started || !m_rows.rewind(tick))
				m_rows.lose();
			m_tick = tick;
		}

		// Every tick below `through` is confirmed.
		void confirm(u32 through) noexcept
		{
			m_confirmed = std::max(m_confirmed, through);
			if (m_started)
				m_rows.confirm(std::min(m_confirmed, m_tick));
		}

		// Writer thread: it has given up, so no further row is sampled.
		void abandon() noexcept
		{
			m_abandoned.store(true, std::memory_order_relaxed);
		}

		basic_ring<Row>& rows() noexcept
		{
			return m_rows;
		}

	private:
		basic_ring<Row> m_rows;
		u32 m_tick = 0, m_confirmed = 0;
		bool m_started = false;
		std::atomic<bool> m_abandoned{false};
	};

	// Writer thread: appends the confirmed rows to `output`, numbering them in file order in their first word. False when a
	// write stops short: `written` then counts the whole rows in the file, which takes no more, and no further row is sampled.
	template <typename Row, typename Output>
	bool write_rows(recorder<Row>& game, Output& output, std::vector<Row>& batch, std::uint64_t& written)
	{
		for (std::size_t n; (n = game.rows().drain(batch.data(), batch.size())) != 0;)
		{
			for (std::size_t i = 0; i < n; ++i)
				batch[i][0] = static_cast<u32>(written + i);
			const std::uint64_t bytes = output.write_checked(batch.data(), n * sizeof(Row));
			written += bytes / sizeof(Row);
			if (bytes != n * sizeof(Row))
			{
				game.abandon();
				return false;
			}
		}
		return true;
	}
} // namespace pbd::move_capture
