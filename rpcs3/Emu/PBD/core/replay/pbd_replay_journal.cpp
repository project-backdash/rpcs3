#include "Emu/PBD/core/replay/pbd_replay_journal.h"

#include "Emu/PBD/core/util/pbd_file_host.h"

namespace pbd::replay
{
	bool journal::sync() const noexcept
	{
		if (!file || std::fflush(file.get()) != 0)
			return false;
		return pbd::file_host::sync(file.get());
	}

	const char* journal::write(const operation& value)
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

	void journal::run(std::uint64_t serial, const operation& value) noexcept
	{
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
	}

	bool journal::submit(operation value)
	{
		const auto next = sequence.load(std::memory_order_relaxed) + 1;
		if (!writer || !writer->submit(next, std::move(value)))
		{
			refused = true;
			return false;
		}
		sequence.store(next, std::memory_order_release);
		return true;
	}

	void journal::start()
	{
		writer = std::make_unique<pbd::numbered_files::background_writer<256, operation>>([this](std::uint64_t serial, const operation& value)
			{
				run(serial, value);
				return pbd::numbered_files::publication_result{true, false, nullptr};
			});
	}

	const char* journal::error() const noexcept
	{
		if (!writer)
			return "replay_journal_not_started";
		if (refused)
			return "replay_journal_queue_full";
		return failed_at.load(std::memory_order_acquire) >= opened_at ? failure.load(std::memory_order_relaxed) : nullptr;
	}

	bool journal::open(const std::filesystem::path& path)
	{
		if (opened)
			return false;
		refused = false;
		opened_at = sequence.load(std::memory_order_relaxed) + 1;
		opened = submit({kind::open, path, {}});
		return opened;
	}

	bool journal::close()
	{
		if (!opened)
			return true;
		opened = false;
		return submit({kind::close, {}, {}});
	}
} // namespace pbd::replay
