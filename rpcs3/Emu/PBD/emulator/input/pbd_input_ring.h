#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_input_taps.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"

#include <array>
#include <optional>

namespace pbd::session_runtime
{
	// Each port has 16 big-endian words. The producer advances one count after writing both ports.
	// Read the count first so a sample still being written cannot look like a completed tap.
	inline std::optional<u16> read_input_ring(pbd::input_taps::ring_reader& ring, u32 port, std::optional<u16> newest = {}, u32* written = nullptr) noexcept
	{
		u32 count = 0;
		std::array<be_t<u16>, 16> stored{};
		if (!guest_memory::read(game_address::input_ring_written, count) || !guest_memory::read_array(game_address::input_ring + 0x20 * port, stored))
			return std::nullopt;
		std::array<u16, 16> slots{};
		for (usz i = 0; i < slots.size(); i++)
			slots[i] = stored[i];
		if (written)
			*written = count;
		return ring.read(slots, count, newest.value_or(slots[(count - 1) & 15]));
	}

	inline bool mapping_matches(u32 port) noexcept
	{
		std::array<be_t<u16>, 16> words{};
		if (!guest_memory::read_array(game_address::controller_mappings + port * 32, words))
			return false;
		for (u32 bit = 0; bit < 16; bit++)
		{
			if (u16{words[bit]} != (bit < 4 ? 0 : 1u << bit))
				return false;
		}
		return true;
	}
} // namespace pbd::session_runtime
