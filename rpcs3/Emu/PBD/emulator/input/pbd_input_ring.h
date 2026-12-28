#pragma once

#include "Emu/PBD/core/input/pbd_input_taps.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/Memory/vm.h"

#include <array>
#include <optional>

namespace pbd::session_runtime
{
	using pad_bits::mapped_mask;

	// One port's word from the game's input ring, with taps written since the previous read held for this one; nothing
	// when unreadable.
	inline std::optional<u16> read_input_ring(pbd::input_taps::ring_reader& ring, u32 port, std::optional<u16> newest = {}, u32* written = nullptr) noexcept
	{
		be_t<u32> count{};
		std::array<be_t<u16>, 16> stored{};
		if (!vm::try_access(input_ring_written_address, &count, sizeof(count), false) ||
			!vm::try_access(input_ring_address + 0x20 * port, stored.data(), sizeof(stored), false))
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
		if (!vm::try_access(mapping_base + port * 32, words.data(), sizeof(words), false))
			return false;
		for (u32 bit = 0; bit < 16; bit++)
		{
			if (u16{words[bit]} != (bit < 4 ? 0 : 1u << bit))
				return false;
		}
		return true;
	}
} // namespace pbd::session_runtime
