#pragma once

#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <cstdio>
#include <memory>

namespace pbd::replay
{
	// Semantic capture stays on the owner. Only this writer opens, appends, syncs and closes recording files. A fault costs
	// the file it happens in: that file takes nothing more, and the next one opens as if nothing had failed.
	class journal
	{
		enum class kind
		{
			open,
			append,
			close
		};
		struct operation
		{
			kind type;
			std::filesystem::path path;
			std::string bytes;
			bool sync = false;
			std::uint32_t game = 0;
		};
		struct output
		{
			std::unique_ptr<std::FILE, int (*)(std::FILE*)> file{nullptr, &std::fclose};
			std::function<void(std::uint32_t, const char*)> report;
			void report_failure(std::uint32_t number, const char* reason) const noexcept;
			// A failure before the latest open belongs to an earlier file.
			std::atomic<const char*> failure{nullptr};
			std::atomic<std::uint64_t> failed_at{0};
			bool sync() const noexcept;
			const char* write(const operation& value);
			void run(std::uint64_t serial, const operation& value) noexcept;
			pbd::numbered_files::background_writer<256, operation> writer;
			explicit output(std::function<void(std::uint32_t, const char*)> on_failure);
		};
		std::shared_ptr<output> sink;
		std::atomic<bool> opened{false}; // the recorder's reader asks without its lock
		bool refused = false;
		std::uint32_t game = 0;
		std::uint64_t opened_at = 1;
		std::atomic<std::uint64_t> sequence{0};
		bool submit(operation value);

	public:
		static constexpr std::size_t max_append_bytes = 65536;
		// The callback must own anything it uses. Slow storage can outlive the session.
		void start(std::function<void(std::uint32_t, const char*)> on_failure = {});
		// Why the last opened file takes nothing more, or null.
		const char* error() const noexcept;
		bool healthy() const noexcept
		{
			return !error();
		}
		explicit operator bool() const noexcept
		{
			return opened;
		}
		// Whether a game's file is open and takes rows.
		bool taking() const noexcept
		{
			return opened && healthy();
		}
		bool open(const std::filesystem::path& path, std::uint32_t number = 0);
		bool append(std::string bytes, bool flush)
		{
			return opened && healthy() && bytes.size() <= max_append_bytes && submit({kind::append, {}, std::move(bytes), flush});
		}
		bool close();
		// The exit is exclusive. Either the last confirmed input or the exit observation can arrive first.
		template <typename AppendEnd>
		bool finish_game(std::uint32_t next, std::uint32_t exit, AppendEnd append_end)
		{
			return !opened || exit == ~0u || next < exit || (next == exit && append_end() && close());
		}
		// The initializer can still own capture after the last boundary callback. Close admission
		// and take the last serial under its lock, then wait without holding up the guest.
		template <typename Finish>
		bool finish(std::mutex& capture, Finish end_capture)
		{
			std::unique_lock lock(capture);
			end_capture();
			const auto last = sequence.load(std::memory_order_acquire);
			lock.unlock();
			return sink && sink->writer.flush(last) && healthy();
		}

		bool drain() const noexcept
		{
			return sink && sink->writer.flush(sequence.load(std::memory_order_acquire)) && healthy();
		}
	};
} // namespace pbd::replay
