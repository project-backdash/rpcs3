#pragma once

#include <cstdint>

class ppu_thread;

namespace pbd::fight_money
{
	// At the initialized character select, before any shop or input; false refuses an unexpected save.
	bool boundary(ppu_thread& owner, std::uint32_t address) noexcept;
} // namespace pbd::fight_money
