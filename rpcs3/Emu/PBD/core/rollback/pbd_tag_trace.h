#pragma once

#include "Emu/PBD/core/peer/pbd_peer_log.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

namespace pbd::frame_presentation
{
	// The guest and renderer submit in one order. Only the worker touches the file, including its first open.
	template <typename File = diagnostics::file, std::size_t Capacity = 4 * 1024 * 1024>
	class tag_output
	{
		struct sink
		{
			File file;
			std::string path, partial;
			bool open(std::string destination)
			{
				path = std::move(destination);
				return !path.empty();
			}
			std::size_t write(const void* source, std::size_t size)
			{
				if (!path.empty())
				{
					if (!file.open(path))
						return 0;
					path.clear();
				}
				// A ring wrap can split a JSON line. Give the rotating file only whole rows.
				const auto* bytes = static_cast<const char*>(source);
				if (partial.empty() && bytes[size - 1] == '\n')
					return file.write(source, size);
				partial.append(bytes, size);
				const auto end = partial.rfind('\n') + 1;
				if (end && file.write(partial.data(), end) != end)
					return 0;
				partial.erase(0, end);
				return size;
			}
		};

		std::mutex mutex;
		std::uint64_t ordinal = 0;
		peer_log::buffered_file<sink, Capacity> queue;

	public:
		bool start(std::string path, void (*incomplete)() noexcept, std::function<void(std::thread&)> cancel = {})
		{
			constexpr std::string_view header = "{\"type\":\"header\",\"schema\":3,\"source\":\"fifo_command_render_token\"}\n";
			return queue.open(std::move(path)) && queue.write(header.data(), header.size()) == header.size() &&
			       queue.start(std::move(cancel), {}, incomplete);
		}
		explicit operator bool() const noexcept
		{
			return static_cast<bool>(queue);
		}

		template <typename Fields, typename Clock = decltype(&pbd::steady_ns)>
		bool submit(Fields fields, Clock clock = pbd::steady_ns) noexcept
		{
			std::lock_guard lock(mutex);
			return queue.write_line([&]
				{
					// The clock, ordinal and thread associations all belong to submission, before any JSON work.
					const auto when = clock();
					json::object_writer row;
					fields(row.integer("ordinal", ++ordinal));
					return row.integer("steady_ns", when).line();
				});
		}
	};
} // namespace pbd::frame_presentation
