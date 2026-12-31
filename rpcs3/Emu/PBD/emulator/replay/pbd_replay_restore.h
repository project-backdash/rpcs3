#pragma once

#include "util/types.hpp"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"

#include <array>
#include <optional>
#include <stdexcept>

class ppu_thread;

namespace pbd::json
{
	struct json_value;
}

// The guest state a fresh-game replay restores at a match start: the context of the game's random generators,
// read from the guest or from the replay file, and the checked guest reads and writes the restore is made of.
namespace pbd::replay_restore
{
	// The big-endian word at `address`; throws when its page cannot be read.
	inline u32 required_word(u32 address)
	{
		if (const std::optional<u32> value = guest_memory::read<u32>(address))
			return *value;
		throw std::runtime_error("native_read_unavailable");
	}

	// Writes `value` at `address` and reads it back; false when either access failed or the guest holds another value.
	template <typename T>
	bool store(u32 address, const T& value)
	{
		T copy = value, readback{};
		return pbd::guest_memory::access(address, &copy, sizeof(copy), true) &&
		       pbd::guest_memory::access(address, &readback, sizeof(readback), false) && readback == value;
	}

	inline bool store_word(u32 address, u32 value)
	{
		return store(address, be_t<u32>{value});
	}

	// The generators a match start reseeds or reads: libc rand()'s seed and table, the flow LCG words, the
	// Mersenne Twister, the network generator, and the style-copying fighter's style and eligibility tables.
	struct generators
	{
		std::array<u8, 140> libc{};
		std::array<be_t<u32>, 2> flow{};
		std::array<be_t<u32>, game_address::mt_words> mt{};
		std::array<be_t<u32>, 3> network{};
		std::array<u8, 18> styles{};
		std::array<u8, 8> eligibility{};
		u32 mt_index = 0;

		// Read from the owner thread's guest state; throws when a part cannot be read or the twister changed meanwhile.
		explicit generators(ppu_thread& owner);
		// Read from a replay file's generator context; throws when a field is missing or out of range.
		explicit generators(const pbd::json::json_value& value);
		// Writes each simulation generator back and reads it back; paired watching retains this boot's ambient MT.
		// The style table is checked separately after the stock producer runs.
		bool apply(ppu_thread& owner, bool preserve_ambient = false) const;
		// Whether the guest's style table already equals the saved one.
		bool style_readback() const;
	};
} // namespace pbd::replay_restore
