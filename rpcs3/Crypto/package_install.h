#pragma once

#include <cstddef>
#include <cstdint>

namespace pkg_install
{
	// A missing optional file is a complete answer. An unreadable directory or file
	// leaves the next boot responsible for discovery.
	struct discovery
	{
		bool complete = true;

		bool found(bool present, bool absent)
		{
			if (!present && !absent)
				complete = false;
			return present;
		}

		// After the walk: a folder can fail to open, or stop answering partway through.
		void listed(const auto& entries)
		{
			if (entries.incomplete())
				complete = false;
		}
	};

	// Publish only complete data after checking for delayed write errors.
	template <class Pending>
	bool publish(Pending& output, bool complete, bool overwrite)
	{
		return complete && output.commit(overwrite, true);
	}

	template <typename File>
	bool write_chunk(File& out, const void* data, std::size_t bytes)
	{
		return out.write_checked(data, bytes) == bytes;
	}

	template <class Read, class Write>
	bool copy_entry(std::uint64_t expected, Read read, Write write)
	{
		std::uint64_t written = 0;
		while (const auto size = read())
		{
			if (size > expected - written || !write(size))
				return false;
			written += size;
		}
		return written == expected;
	}

	// A worker can finish before publishing any progress, including on version refusal.
	constexpr bool stop_polling(int index, int count, bool finished)
	{
		return finished || index == count;
	}
}
