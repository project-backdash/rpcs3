#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "util/types.hpp"
#include <span>

class ppu_thread;

namespace pbd::replay_carry
{
	bool actor_context(ppu_thread& owner, u64 generation, std::span<const replay_memory::body_signature> signatures);
}
