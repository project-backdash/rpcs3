#pragma once

#include <string_view>

namespace pbd::freeze_probe
{
	class rematch_stall
	{
		bool enabled = false, used = false;

	public:
		static constexpr unsigned milliseconds = 6000;
		explicit rematch_stall(std::string_view value = {}) : enabled(value == "1") {}

		// Only the main PPU calls this after the Rematch handler's code and scene checks. A process gets
		// one deliberate stall, so resident sessions and later Rematches resume ordinary behavior.
		bool take(bool rematch, bool live) noexcept
		{
			if (!enabled || used || !rematch || !live)
				return false;
			used = true;
			return true;
		}
	};
} // namespace pbd::freeze_probe
