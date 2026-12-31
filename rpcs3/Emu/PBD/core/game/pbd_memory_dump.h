#pragma once

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

// The DRMD001 snapshot: magic, page count, then each mapped page's address and bytes, little-endian; unmapped pages are
// left out.
namespace pbd::memory_dump
{
	inline constexpr std::uint32_t page_size = 4096;
	inline constexpr std::array<std::uint8_t, 8> magic{'D', 'R', 'M', 'D', '0', '0', '1', 0};
	inline constexpr std::size_t header_size = 12;
	inline constexpr std::uint64_t record_size = 4 + page_size;
	// At most this many ranges in one paste request.
	inline constexpr std::size_t max_ranges = 64;

	// The guest bytes from `begin` up to `end`, `end` excluded.
	struct range
	{
		std::uint32_t begin = 0;
		std::uint32_t end = 0;
	};

	constexpr std::array<std::uint8_t, 4> little_bytes(std::uint32_t value) noexcept
	{
		std::array<std::uint8_t, 4> out{};
		bytes::store(out, 0, value);
		return out;
	}

	// Where record `index` starts in the file; its page's bytes follow its 4-byte address.
	constexpr std::uint64_t record_offset(std::uint32_t index) noexcept
	{
		return header_size + index * record_size;
	}

	// Preflight the disjoint, page-aligned anchor ranges without reading any guest bytes.
	template <typename Mapped>
	bool fits(std::span<const range> ranges, std::uint64_t room, Mapped mapped)
	{
		std::uint32_t pages = 0;
		for (const auto& area : ranges)
			for (std::uint64_t address = area.begin; address < area.end; address += page_size)
				if (mapped(static_cast<std::uint32_t>(address)) && record_offset(++pages) > room)
					return false;
		return room >= header_size;
	}

	// The page count `header` declares, when its magic is right and the file is exactly as long as that count needs.
	std::optional<std::uint32_t> page_count(std::span<const std::uint8_t> header, std::uint64_t file_size) noexcept;

	// Writes the snapshot of `ranges`, the page count last over its placeholder. Returns the page count, or nothing
	// when a write failed.
	template <typename ReadPage, typename Sink>
	std::optional<std::uint32_t> write(std::span<const range> ranges, ReadPage&& read, Sink& out)
	{
		const auto earlier = [](range a, range b) { return a.begin < b.begin; };
		std::vector<range> sorted;
		if (!std::is_sorted(ranges.begin(), ranges.end(), earlier))
		{
			sorted.assign(ranges.begin(), ranges.end());
			std::sort(sorted.begin(), sorted.end(), earlier);
			ranges = sorted;
		}
		if (!out.put(magic) || !out.put(little_bytes(0)))
			return std::nullopt;
		std::uint32_t count = 0;
		std::array<std::uint8_t, page_size> page{};
		std::uint64_t next = 0;
		for (const range& area : ranges)
		{
			next = std::max<std::uint64_t>(next, area.begin - area.begin % page_size);
			for (; next < area.end; next += page_size)
			{
				const auto at = static_cast<std::uint32_t>(next);
				if (!read(at, std::span<std::uint8_t, page_size>(page)))
					continue;
				if (!out.put(little_bytes(at)) || !out.put(page))
					return std::nullopt;
				++count;
			}
		}
		if (!out.put_at(magic.size(), little_bytes(count)))
			return std::nullopt;
		return count;
	}

	// The file offset of each held page's bytes, by guest address; nothing when an address is unaligned or repeats.
	using page_index = std::unordered_map<std::uint32_t, std::uint64_t>;
	std::optional<page_index> index_pages(std::span<const std::uint32_t> addresses);

	// One copy into guest memory: `size` bytes to `address`, read from `offset` in the snapshot. It never crosses a page.
	struct piece
	{
		std::uint32_t address = 0;
		std::uint32_t size = 0;
		std::uint64_t offset = 0;
	};

	struct paste_plan
	{
		std::vector<piece> pieces;
		std::uint64_t absent = 0; // bytes of the range on pages the snapshot does not hold
	};

	// The copies that paste `wanted` from a snapshot holding `pages`.
	paste_plan plan(const page_index& pages, range wanted);

	// What pasting one range did: the bytes written, how many of them differed from what the guest held and where the
	// first and the last of those were, and the bytes skipped because the snapshot lacks them or the guest cannot write them.
	struct paste_stats
	{
		std::uint64_t written = 0, changed = 0, absent = 0, unwritable = 0;
		std::uint32_t first_change = 0, last_change = 0;

		// Adds `pasted`, written at `address` over `held`.
		void add(std::uint32_t address, std::span<const std::uint8_t> held, std::span<const std::uint8_t> pasted) noexcept;
	};

	// A paste request: "<snapshot file>;<begin>-<end>[,<begin>-<end>...]", each address in hex with or without 0x. The file
	// name ends at the last ';', so a path that holds one still reads.
	template <typename Char>
	struct paste_request
	{
		std::basic_string_view<Char> file;
		std::vector<range> ranges;
	};

	namespace detail
	{
		template <typename Char>
		constexpr bool hex_u32(std::basic_string_view<Char> text, std::uint32_t& value) noexcept
		{
			if (text.size() > 2 && text[0] == Char{'0'} && (text[1] == Char{'x'} || text[1] == Char{'X'}))
				text.remove_prefix(2);
			if (text.empty() || text.size() > 8)
				return false;
			std::uint32_t out = 0;
			for (const Char c : text)
			{
				const int digit = pbd::json::hex_digit(c);
				if (digit < 0)
					return false;
				out = out << 4 | static_cast<std::uint32_t>(digit);
			}
			value = out;
			return true;
		}
	} // namespace detail

	// The request `text` spells; nothing when the file name is empty, a range is malformed or empty, or there are more
	// than max_ranges of them.
	template <typename Char>
	std::optional<paste_request<Char>> parse_paste(std::basic_string_view<Char> text)
	{
		const auto split = text.rfind(Char{';'});
		if (split == text.npos || split == 0)
			return std::nullopt;
		paste_request<Char> out{text.substr(0, split), {}};
		auto rest = text.substr(split + 1);
		while (true)
		{
			const auto comma = rest.find(Char{','});
			const auto item = rest.substr(0, comma);
			const auto dash = item.find(Char{'-'});
			range wanted;
			if (dash == item.npos || out.ranges.size() == max_ranges || !detail::hex_u32(item.substr(0, dash), wanted.begin) ||
				!detail::hex_u32(item.substr(dash + 1), wanted.end) || wanted.begin >= wanted.end)
				return std::nullopt;
			out.ranges.push_back(wanted);
			if (comma == rest.npos)
				return out;
			rest.remove_prefix(comma + 1);
		}
	}
} // namespace pbd::memory_dump
