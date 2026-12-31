#pragma once

#include <cstdint>

namespace rsx::FIFO
{
	struct checkpoint
	{
		std::uint32_t position;
		std::uint32_t count;
	};

	// restore_state expects the address of the first argument still to execute.
	constexpr checkpoint resume_at(std::uint32_t get, std::uint32_t remaining, bool again)
	{
		if (again)
			return {get, remaining + 1};
		return {remaining ? get + 4 : get, remaining};
	}
}
