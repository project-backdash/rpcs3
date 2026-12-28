#pragma once

#include <cstdint>

class ppu_thread;

namespace pbd::fight_money
{
	// Checks the profile and card balance words at the initialized character select, before any shop or input, and writes
	// those that differ from balance_limit. Words that cannot be written keep their value.
	void boundary(ppu_thread& owner, std::uint32_t address) noexcept;
} // namespace pbd::fight_money
