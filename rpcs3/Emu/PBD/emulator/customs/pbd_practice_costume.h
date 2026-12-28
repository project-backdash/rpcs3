#pragma once

#include <cstdint>
#include <optional>

class ppu_thread;

// Practice's costume pick: opened from the character select, and written to the fighter's record while the fight loads.
namespace pbd::practice_costume
{
	std::optional<std::uint16_t> select_word(std::uint32_t port, std::uint16_t raw) noexcept;
	void boundary(ppu_thread& ppu, std::uint64_t generation) noexcept;
} // namespace pbd::practice_costume
