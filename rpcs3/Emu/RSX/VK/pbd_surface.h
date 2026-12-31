#pragma once

#include <cstdint>
#include <vector>

namespace pbd::surface
{
	// The client still determines when to recreate. An acquired image determines where to draw and probe.
	template <class Size>
	Size render_size(const auto& swapchain)
	{
		const auto image = swapchain.get_image_extent();
		return {image.width, image.height};
	}

	// What a surface offers. A successful second call can report fewer entries. Zero is itself a valid present mode.
	template <class Entry>
	std::vector<Entry> offered(auto query)
	{
		std::uint32_t count = 0;
		if (!query(&count, nullptr) || !count)
			return {};
		std::vector<Entry> entries(count);
		if (!query(&count, entries.data()) || count > entries.size())
			return {};
		entries.resize(count);
		return entries;
	}

	// A surface supports pairs of a format and a colour space, so both come from the same entry of `pairs`, which is not
	// empty. A lone entry without a format leaves the format to the caller.
	template <class Pair>
	Pair choose_format(const std::vector<Pair>& pairs, const Pair& preferred, decltype(Pair::format) any)
	{
		if (pairs.size() == 1 && pairs.front().format == any)
			return {preferred.format, pairs.front().colorSpace};
		const Pair* chosen = nullptr;
		for (const auto& pair : pairs)
		{
			if (pair.format != preferred.format)
				continue;
			if (pair.colorSpace == preferred.colorSpace)
				return pair;
			if (!chosen)
				chosen = &pair;
		}
		return chosen ? *chosen : pairs.front();
	}
}
