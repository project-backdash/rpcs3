#include "Emu/PBD/core/rollback/pbd_checkpoint_write_plan.h"

#include "Emu/PBD/core/rollback/pbd_rewind_ranges.h"

namespace pbd::checkpoint_memory
{
	void write_plan::build(const std::vector<u32>& pages, std::vector<std::pair<u64, u64>> exclusions)
	{
		exclude_mask.assign(pages.size() * 4096ull, 0);
		exclude_ranges = std::move(exclusions);
		for (const auto& [begin, end] : game_address::write_exclusions)
			exclude_ranges.emplace_back(begin, end);
		std::erase_if(exclude_ranges, [](const auto& range)
			{
				return range.first >= range.second;
			});
		std::sort(exclude_ranges.begin(), exclude_ranges.end());
		for (const auto& [begin, end] : exclude_ranges)
			for (usz i = 0; i < pages.size(); ++i)
			{
				const u64 lo = std::max<u64>(begin, pages[i]), hi = std::min<u64>(end, u64{pages[i]} + 4096);
				for (u64 a = lo; a < hi; ++a)
					exclude_mask[i * 4096 + a - pages[i]] = 1;
			}
		restore_spans.clear();
		restore_runs.clear();
		for (u32 i = 0; i < pages.size(); ++i)
			for (u32 o = 0; o < 4096;)
			{
				if (exclude_mask[i * 4096ull + o])
				{
					++o;
					continue;
				}
				const u32 first = o;
				while (o < 4096 && !exclude_mask[i * 4096ull + o])
					++o;
				restore_spans.push_back({i, static_cast<u16>(first), static_cast<u16>(o - first)});
			}
		for (const auto& span : restore_spans)
		{
			const u32 address = pages[span.page] + span.offset;
			const u64 offset = span.page * 4096ull + span.offset;
			if (!restore_runs.empty() && u64{restore_runs.back().address} + restore_runs.back().length == address &&
				restore_runs.back().image_offset + restore_runs.back().length == offset && restore_runs.back().length < 0x100000)
				restore_runs.back().length += span.length;
			else
				restore_runs.push_back({address, offset, span.length});
		}
	}
} // namespace pbd::checkpoint_memory
