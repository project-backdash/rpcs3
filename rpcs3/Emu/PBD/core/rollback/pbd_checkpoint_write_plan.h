#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

// The checkpoint writer's exclusions and ordered copies. The callback is the guest-memory boundary, also used by tests.
namespace pbd::checkpoint_memory
{
	using u8 = std::uint8_t;
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	using usz = std::size_t;

	// What a restore writes of the checkpoint's pages: everything but the excluded bytes, in runs as long as they can be. The
	// calls take the pages the plan was built for. A plan that was never built writes nothing and says so.
	class write_plan
	{
		struct write_span
		{
			u32 page;
			u16 offset, length;
		};
		struct write_run
		{
			u32 address;
			u64 image_offset;
			u32 length;
		};
		std::vector<u8> exclude_mask;
		std::vector<std::pair<u64, u64>> exclude_ranges;
		std::vector<write_span> restore_spans;
		std::vector<write_run> restore_runs;

	public:
		// Asked for each byte that differs between two images, so its body stays in the header.
		bool excluded_at(usz page, u32 offset) const noexcept
		{
			const usz slot = page * 4096 + offset;
			return slot < exclude_mask.size() && exclude_mask[slot];
		}

		// `exclusions` are [begin, end) and come on top of the ranges that no checkpoint writes.
		void build(const std::vector<u32>& pages, std::vector<std::pair<u64, u64>> exclusions = {});

		// Use the same page order as build(). Addresses are already in restore_runs. Only the image extent is checked here.
		template <typename Write>
		bool write_pages_except(const std::vector<u32>& pages, std::vector<u8>& image, u64& written, Write&& write) const noexcept
		{
			if (image.size() != pages.size() * 4096ull || exclude_mask.size() != image.size())
				return false;
			for (const auto& r : restore_runs)
			{
				if (!write(r.address, std::span<const u8>{image.data() + r.image_offset, r.length}))
					return false;
				written += r.length;
			}
			return true;
		}

		// Writes one 4 KiB page from image, skipping declared exclusion spans (the rolling undo honours the same
		// never-restored spans as the static restore write). excluded accumulates the skipped byte count.
		template <typename Write>
		bool write_page_except_ranges(u32 page, const u8* image, u64& excluded, Write&& write) const noexcept
		{
			// A built plan holds at least the ranges that no checkpoint writes.
			if (exclude_ranges.empty())
				return false;
			u32 o = 0;
			for (const auto& [begin, end] : exclude_ranges)
			{
				if (end <= page || begin >= page + 4096ull)
					continue;
				const u32 lo = static_cast<u32>(std::max<u64>(begin, page) - page), hi = static_cast<u32>(std::min<u64>(end, page + 4096ull) - page);
				if (lo > o && !write(page + o, std::span<const u8>{image + o, lo - o}))
					return false;
				if (hi > o)
					excluded += hi - std::max(lo, o);
				o = std::max(o, hi);
			}
			return o >= 4096 || write(page + o, std::span<const u8>{image + o, 4096 - o});
		}
	};
} // namespace pbd::checkpoint_memory
