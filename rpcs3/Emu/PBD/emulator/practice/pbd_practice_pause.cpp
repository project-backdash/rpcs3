#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_pause.h"
#include "Emu/PBD/core/game/pbd_code_digest.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"

#include <array>

using namespace pbd::session_runtime;
using pbd::guest_memory::read_word;

practice_pause_observation pbd::session_runtime::read_practice_pause() noexcept
{
	practice_pause_observation result;
	u32 mode = 0;
	const bool mode_read = read_word(pbd::supported_game::game_mode_address, mode);
	const bool counter_read = read_word(game_address::battle_counter, result.counter);
	// The native pause predicate reads two words of the pause manager. Guard its code and storage instead of the cached
	// inverse flag.
	constexpr code_digest::site<11> code{{0x1ca6c, 0x1ca74, 0x1ca80, 0x1cad4, 0x154a8, 0x154c4, 0x154d8, 0x154e4, 0x154f0,
											 0x15584, 0x1583c},
		code_digest::parse("b1b4e5014a7bbc7606185b93b39ecedd72d15e6d9abe127c51169dba67b4c5de")};
	if (!pbd::guest_code::matches(code))
		return result;
	u32 pointer = 0, pointer_after = 0;
	std::array<be_t<u32>, 4> manager{}, manager_after{};
	if (!read_word(game_address::input_blocked_toc_slot, pointer) || pointer != game_address::input_blocked ||
		!guest_memory::read_array(pointer, manager) ||
		!guest_memory::read_array(pointer, manager_after) ||
		manager != manager_after || !read_word(game_address::input_blocked_toc_slot, pointer_after) || pointer_after != pointer)
		return result;
	const u32 blocked = manager[0];
	result.menu = manager[3];
	result.valid = mode_read && mode == pbd::supported_game::practice_mode && counter_read;
	result.paused = !result.valid || blocked != 0 || result.menu != 0;
	return result;
}
