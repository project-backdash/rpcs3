#pragma once

#include "util/types.hpp"
#include "Emu/Cell/PPUInterpreter.h"

#include <vector>

// The slots of the functions RPCS3 implements itself (HLE). They are numbered in the order in which the functions
// register, which follows the linker and moves with unrelated code changes, while a checkpoint holds raw slot addresses.
// So every function has a key, and at boot it gets the slot that a fixed table gives its key. See docs/pbd-hle-order.md.
namespace pbd::hle_slots
{
	// Describes the function that registers next, in slot `at`. `index` is where the registration keeps its slot number.
	void describe(usz at, const char* key, u32* index);

	// A mismatch with the loaded checkpoint stops the launch before guest code uses these slots.
	void refuse_other_table(u64 digest);

	// Puts both parallel lists of ppu_function_manager into the fixed order, before any slot is used, and returns the new
	// slot of each old one. A checkpoint made with another table stops the launch (PBD_HLE_ORDER_EXPECT, exit 79).
	std::vector<u32> pin(std::vector<ppu_intrp_func_t>& functions, std::vector<ppu_intrp_func_t>& trampolines);
} // namespace pbd::hle_slots
