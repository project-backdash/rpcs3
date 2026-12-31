#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace pbd::replay_checkpoint
{
	// The first write after the checkpoint saves the old page. A second write must leave that copy intact.
	class page_journal
	{
		static constexpr std::size_t page_size = 4096;
		static constexpr std::size_t write_limit = 4096;
		using page_set = std::bitset<(std::size_t{1} << 20)>;
		std::unique_ptr<page_set> present;

		void build_index();

	public:
		std::vector<std::uint32_t> pages;
		std::vector<std::uint8_t> bytes;
		bool overflow = false;

		std::uint64_t storage_bytes() const noexcept
		{
			return bytes.capacity() + pages.capacity() * sizeof(std::uint32_t) + (present ? sizeof(page_set) : 0);
		}

		// A decoded journal can become writable again when the player returns to a bookmark.
		void prepare();
		void clear() noexcept;
		void seal() noexcept;

		// Runs inside the write fault of the game, once for each page, so its body stays in the header.
		bool capture(std::uint32_t address, const std::uint8_t* source) noexcept
		{
			if (overflow || (present && (*present)[address / page_size]))
				return false;
			// A fault cannot allocate. Refuse the restore if the checkpoint lacks room for a full page.
			if (!present || pages.size() >= write_limit || pages.size() == pages.capacity() ||
				bytes.capacity() - bytes.size() < page_size)
			{
				overflow = true;
				return false;
			}
			pages.push_back(address);
			bytes.insert(bytes.end(), source, source + page_size);
			(*present)[address / page_size] = true;
			return true;
		}

		// An incomplete page image marks the journal unusable. Eviction runs at a boundary. The combined journal can exceed the limit for a single checkpoint.
		void fold(const page_journal& newer);
	};
} // namespace pbd::replay_checkpoint
