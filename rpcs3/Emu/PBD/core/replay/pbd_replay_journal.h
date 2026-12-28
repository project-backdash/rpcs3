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
		};
		std::unique_ptr<std::FILE, int (*)(std::FILE*)> file{nullptr, &std::fclose};
		bool opened = false, refused = false;
		std::uint64_t opened_at = 1;
		std::atomic<std::uint64_t> sequence{0};
		// The writer's last failed operation. One from before the last open belongs to an earlier file.
		std::atomic<const char*> failure{nullptr};
		std::atomic<std::uint64_t> failed_at{0};
		std::unique_ptr<pbd::numbered_files::background_writer<256, operation>> writer;

		bool sync() const noexcept;
		// Returns why the operation failed, or null.
		const char* write(const operation& value);
		void run(std::uint64_t serial, const operation& value) noexcept;
		bool submit(operation value);

	public:
		static constexpr std::size_t max_append_bytes = 65536;
		void start();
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
		bool open(const std::filesystem::path& path);
		bool append(std::string bytes, bool flush)
		{
			return opened && healthy() && bytes.size() <= max_append_bytes && submit({kind::append, {}, std::move(bytes), flush});
		}
		bool close();
		bool drain() const noexcept
		{
			return writer && writer->flush(sequence.load(std::memory_order_acquire)) && healthy();
		}
	};
} // namespace pbd::replay
