#include "Emu/PBD/core/game/pbd_memory_dump.h"

#include <algorithm>

namespace pbd::memory_dump
{
	std::optional<std::uint32_t> page_count(std::span<const std::uint8_t> header, std::uint64_t file_size) noexcept
	{
		if (header.size() < header_size || !std::equal(magic.begin(), magic.end(), header.begin()))
			return std::nullopt;
		const std::uint32_t count = bytes::load<std::uint32_t>(header, magic.size());
		if (file_size != record_offset(count))
			return std::nullopt;
		return count;
	}

	std::optional<page_index> index_pages(std::span<const std::uint32_t> addresses)
	{
		page_index pages;
		pages.reserve(addresses.size());
		for (std::size_t i = 0; i < addresses.size(); ++i)
			if (addresses[i] % page_size || !pages.emplace(addresses[i], record_offset(static_cast<std::uint32_t>(i)) + 4).second)
				return std::nullopt;
		return pages;
	}

	paste_plan plan(const page_index& pages, range wanted)
	{
		paste_plan out;
		for (std::uint64_t at = wanted.begin; at < wanted.end;)
		{
			const std::uint64_t page = at - at % page_size;
			const std::uint64_t stop = std::min<std::uint64_t>(wanted.end, page + page_size);
			const auto size = static_cast<std::uint32_t>(stop - at);
			if (const auto found = pages.find(static_cast<std::uint32_t>(page)); found != pages.end())
				out.pieces.push_back({static_cast<std::uint32_t>(at), size, found->second + (at - page)});
			else
				out.absent += size;
			at = stop;
		}
		return out;
	}

	void paste_stats::add(std::uint32_t address, std::span<const std::uint8_t> held, std::span<const std::uint8_t> pasted) noexcept
	{
		written += pasted.size();
		for (std::size_t i = 0; i < pasted.size() && i < held.size(); ++i)
		{
			if (held[i] == pasted[i])
				continue;
			const std::uint32_t at = address + static_cast<std::uint32_t>(i);
			if (!changed++)
				first_change = at;
			last_change = at;
		}
	}
} // namespace pbd::memory_dump
