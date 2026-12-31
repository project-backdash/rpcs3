#include "stdafx.h"
#include "pbd_pad_synth.h"

#include "Emu/Cell/ErrorCodes.h"
#include "Emu/Memory/vm_ptr.h"
#include "Emu/Cell/Modules/cellPad.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <cstdlib>
#include <mutex>

namespace pbd::pad_read
{
	namespace
	{
		// PBD_PAD_SYNTH="<seed>" replaces real pads' digital words with directions and face buttons held for 40..280 ms of
		// host time. System buttons are excluded and virtual (LDD) pads stay neutral.
		struct synth_state
		{
			bool enabled = false;
			u64 random = 0;
			u64 next_change_us[2]{};
			u16 d1[2]{}, d2[2]{};
		};

		synth_state& synth()
		{
			static synth_state state = []
			{
				synth_state s;
				if (const auto* value = pbd::configuration::current().find("PBD_PAD_SYNTH"); value && *value)
				{
					s.enabled = true;
					s.random = 0x9e3779b97f4a7c15ull ^ (std::strtoull(value, nullptr, 10) + 1) * 0xbf58476d1ce4e5b9ull;
				}
				return s;
			}();
			return state;
		}

		// The generator's next value (xorshift64*).
		u64 synth_next(synth_state& state)
		{
			u64 x = state.random;
			x ^= x >> 12;
			x ^= x << 25;
			x ^= x >> 27;
			state.random = x;
			return x * 0x2545f4914f6cdd1dull;
		}
	} // namespace

	bool synthesize_pad(u32 port, u16& digital1, u16& digital2)
	{
		auto& state = synth();
		if (!state.enabled || port > 1)
			return false;
		static std::mutex mutex;
		std::lock_guard lock(mutex);
		const u64 now_us = steady_us();
		if (now_us >= state.next_change_us[port])
		{
			constexpr u16 directions[8] = {0, 0, CELL_PAD_CTRL_LEFT, CELL_PAD_CTRL_RIGHT, CELL_PAD_CTRL_DOWN, CELL_PAD_CTRL_UP,
				CELL_PAD_CTRL_DOWN | CELL_PAD_CTRL_LEFT, CELL_PAD_CTRL_DOWN | CELL_PAD_CTRL_RIGHT};
			state.d1[port] = directions[synth_next(state) % 8];
			u16 buttons = 0;
			const u64 r = synth_next(state);
			if (r % 3 == 0)
				buttons |= CELL_PAD_CTRL_SQUARE;
			if ((r >> 8) % 3 == 0)
				buttons |= CELL_PAD_CTRL_TRIANGLE;
			if ((r >> 16) % 4 == 0)
				buttons |= CELL_PAD_CTRL_CROSS;
			if ((r >> 24) % 4 == 0)
				buttons |= CELL_PAD_CTRL_CIRCLE;
			state.d2[port] = buttons;
			state.next_change_us[port] = now_us + 40000 + synth_next(state) % 240000;
		}
		digital1 = state.d1[port];
		digital2 = state.d2[port];
		return true;
	}
} // namespace pbd::pad_read
