#pragma once

#include "pbd_mismatch_transition.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace pbd::mismatch_bundle
{
	enum class status
	{
		complete,
		partial,
		unavailable
	};
	struct result
	{
		status state = status::unavailable;
		std::uint64_t bytes = 0;
		std::uint32_t ticks = 0;
	};
	inline const char* name(status state) noexcept
	{
		switch (state)
		{
		case status::complete: return "complete";
		case status::partial: return "partial";
		default: return "unavailable";
		}
	}

	// Version two appends the boundary observations after each unchanged trio of regions.
	template <typename Sink, typename Region>
	result write(Sink& sink, std::int32_t failing, Region region)
	{
		result out;
		if (failing < 0 || !sink)
			return out;
		const auto piece = [&](const void* bytes, std::size_t size)
		{
			const auto count = sink.write(bytes, size);
			out.bytes += count;
			return count == size;
		};
		out.state = status::partial;
		const auto tick = static_cast<std::uint32_t>(failing);
		if (!piece("DRMM0002", 8) || !piece(&tick, 4))
			return out;
		for (std::uint32_t t = static_cast<std::uint32_t>(std::max<std::int32_t>(0, failing - 16)); t <= tick; ++t)
		{
			const auto& slot = region(static_cast<std::uint32_t>(t));
			if (slot.tag != static_cast<std::uint32_t>(t) + 1)
				continue;
			const auto index = static_cast<std::uint32_t>(t);
			if (!piece(&index, 4) || !piece(slot.r0.data(), slot.r0.size()) ||
				!piece(slot.r1.data(), slot.r1.size()) || !piece(slot.r2.data(), slot.r2.size()) ||
				!piece(&slot.transition, sizeof(slot.transition)))
				return out;
			++out.ticks;
		}
		if (sink.sync() && out.ticks == std::min<std::uint32_t>(17, tick + 1))
			out.state = status::complete;
		return out;
	}
} // namespace pbd::mismatch_bundle
