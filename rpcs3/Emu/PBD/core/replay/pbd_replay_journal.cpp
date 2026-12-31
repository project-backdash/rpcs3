#include "Emu/PBD/core/replay/pbd_replay_journal.h"

#include "Emu/PBD/core/util/pbd_file_host.h"

namespace pbd::replay
{
	bool journal::output::sync() const noexcept
	{
		if (!file || std::fflush(file.get()) != 0)
			return false;
		return pbd::file_host::sync(file.get());
	}

	const char* journal::output::write(const operation& value)
	{
		if (value.type == kind::open)
		{
			// Also ends a file whose close found the queue full.
			file.reset(pbd::file_host::open_new(value.path));
			if (!file)
				return "replay_journal_open_failed";
			std::setvbuf(file.get(), nullptr, _IONBF, 0);
			return nullptr;
		}
		if (!file)
			return "replay_journal_not_open";
		if (value.type == kind::close)
		{
			const bool synced = sync();
			const bool closed = std::fclose(file.release()) == 0;
			return synced && closed ? nullptr : "replay_journal_close_failed";
		}
		if (std::fwrite(value.bytes.data(), 1, value.bytes.size(), file.get()) != value.bytes.size() ||
			(value.sync && !sync()))
			return "replay_journal_write_failed";
		return nullptr;
	}

	void journal::output::report_failure(std::uint32_t number, const char* reason) const noexcept
	{
		try
		{
			if (report)
				report(number, reason);
		}
		catch (...)
		{
			// The journal retains its own failure even if the log cannot accept it.
		}
	}

	void journal::output::run(std::uint64_t serial, const operation& value) noexcept
	{
		// An earlier failure closed this file. Its queued suffix cannot replace the original error.
		if (value.type != kind::open && !file)
			return;
		const char* error = nullptr;
		try
		{
			error = write(value);
		}
		catch (...)
		{
			error = "replay_journal_failed";
		}
		if (!error)
			return;
		file.reset();
		failure.store(error, std::memory_order_relaxed);
		failed_at.store(serial, std::memory_order_release);
		report_failure(value.game, error);
	}

	bool journal::submit(operation value)
	{
		value.game = game;
		const auto next = sequence.load(std::memory_order_relaxed) + 1;
		if (!sink || !sink->writer.submit(next, std::move(value)))
		{
			if (sink && !refused)
				sink->report_failure(game, "replay_journal_queue_full");
			refused = true;
			return false;
		}
		sequence.store(next, std::memory_order_release);
		return true;
	}

	journal::output::output(std::function<void(std::uint32_t, const char*)> on_failure)
		: report(std::move(on_failure)), writer([this](std::uint64_t serial, const operation& value)
											 {
												 run(serial, value);
												 return pbd::numbered_files::publication_result{true, false, nullptr};
											 },
											 pbd::numbered_files::until_stop, false)
	{
	}

	void journal::start(std::function<void(std::uint32_t, const char*)> on_failure)
	{
		auto next = std::make_shared<output>(std::move(on_failure));
		sink = next->writer.start_owned(next, [](output& done)
			{
				done.file.reset();
			});
	}

	const char* journal::error() const noexcept
	{
		if (!sink)
			return "replay_journal_not_started";
		if (refused)
			return "replay_journal_queue_full";
		return sink->failed_at.load(std::memory_order_acquire) >= opened_at ? sink->failure.load(std::memory_order_relaxed) : nullptr;
	}

	bool journal::open(const std::filesystem::path& path, std::uint32_t number)
	{
		if (opened)
			return false;
		game = number;
		refused = false;
		opened_at = sequence.load(std::memory_order_relaxed) + 1;
		const bool submitted = submit({kind::open, path, {}});
		opened = submitted;
		return submitted;
	}

	bool journal::close()
	{
		if (!opened)
			return true;
		opened = false;
		return submit({kind::close, {}, {}});
	}
} // namespace pbd::replay
