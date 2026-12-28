#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "util/logs.hpp"
#include "util/types.hpp"
#include <span>

class ppu_thread;

namespace pbd::replay_carry
{
	bool actor_context(ppu_thread& owner, u64 generation, std::span<const replay_memory::body_signature> signatures);

	// Runs one read or write of guest memory. An exception is logged as that step's failure and counts as refused.
	template <typename Step>
	bool logging_failure(logs::channel& log, const char* what, Step&& step) noexcept
	{
		try
		{
			return step();
		}
		catch (...)
		{
			log.error("%s failed: %s", what, pbd::current_exception_text());
			return false;
		}
	}
} // namespace pbd::replay_carry
