#include "Emu/PBD/core/practice/pbd_practice_takes.h"

#include <algorithm>

namespace pbd::practice::controls
{
	std::span<const std::uint16_t> take_body(std::span<const std::uint16_t> original, std::size_t chord_tail) noexcept
	{
		return original.first(original.size() - (std::min)(chord_tail, original.size()));
	}

	std::size_t leading_neutral_frames(std::span<const std::uint16_t> original) noexcept
	{
		std::size_t first = 0;
		while (first < original.size() && original[first] == 0)
			++first;
		return first;
	}

	std::size_t trailing_neutral_frames(std::span<const std::uint16_t> original) noexcept
	{
		std::size_t end = original.size();
		while (end > 0 && original[end - 1] == 0)
			--end;
		return original.size() - end;
	}

	std::span<const std::uint16_t> playback_frames(std::span<const std::uint16_t> original,
		std::size_t leading, std::size_t trailing, bool trim) noexcept
	{
		if (!trim)
			return original;
		const std::size_t first = (std::min)(leading, original.size());
		const std::size_t end = original.size() - (std::min)(trailing, original.size() - first);
		return original.subspan(first, end - first);
	}

	bool has_input(std::span<const std::uint16_t> frames) noexcept
	{
		return std::any_of(frames.begin(), frames.end(), [](std::uint16_t word)
			{
				return word != 0;
			});
	}

	bool playback_available(const std::array<unsigned, slot_count>& weights) noexcept
	{
		return std::any_of(weights.begin(), weights.end(), [](unsigned weight)
			{
				return weight != 0;
			});
	}

	std::array<unsigned, slot_count> percentages(const std::array<unsigned, slot_count>& weights)
	{
		std::array<unsigned, slot_count> result{}, remainder{};
		unsigned total = 0, assigned = 0;
		for (auto weight : weights)
			total += weight;
		if (!total)
			return result;
		for (std::size_t i = 0; i < result.size(); ++i)
		{
			result[i] = weights[i] * 100 / total;
			remainder[i] = weights[i] * 100 % total;
			assigned += result[i];
		}
		while (assigned < 100)
		{
			const auto best = std::max_element(remainder.begin(), remainder.end());
			++result[static_cast<std::size_t>(best - remainder.begin())];
			*best = 0;
			++assigned;
		}
		return result;
	}
} // namespace pbd::practice::controls
