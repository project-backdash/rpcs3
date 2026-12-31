#pragma once

#include <cstdint>

class ppu_thread;
namespace pbd::match_indicators
{
	struct checkpoint;
}

namespace pbd::match_observer
{
	void boundary(ppu_thread& ppu, std::uint64_t generation, std::uint32_t index, std::uint32_t confirmed,
		const match_indicators::checkpoint* saved) noexcept;
	void restored(std::uint32_t index) noexcept;
	void rewind() noexcept;
	void event(ppu_thread& ppu, std::uint32_t address) noexcept;
} // namespace pbd::match_observer
