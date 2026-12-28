#pragma once

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <cstdint>
#include <bit>
#include <string>

namespace pbd::session_start
{
	inline constexpr bool entry_counter_recovery(bool peer, bool soft, bool after_start) noexcept
	{
		return after_start && (peer || soft);
	}
	inline constexpr std::int32_t counter_offset(std::uint32_t actual, std::uint32_t initial, std::uint32_t index) noexcept
	{
		return std::bit_cast<std::int32_t>(actual - initial - index);
	}

	// Keyread may reset the input counter before or after the main thread increments it.
	// A reset after the increment is valid even when this update already entered at zero.
	inline constexpr bool input_counter_restarted(std::uint32_t before, std::uint32_t after, bool completed) noexcept
	{
		return completed && after == 0 ? true : before != 0 && after == (completed ? 1u : 0u);
	}

	struct phase
	{
		std::uint32_t scene = 0, pending = ~std::uint32_t{0};
		bool verified = false;
	};

	// Pending selects the next native dispatcher case; the completed battle counter is one update late.
	inline constexpr bool permits_skip(const phase& next) noexcept
	{
		if (!next.verified || !supported_game::battle_scene(next.scene))
			return false;
		// The first result phase consumes the stock round replay's skip mask; the KO setup and round call do not.
		namespace battle_phase = supported_game::battle_phase;
		return next.pending <= battle_phase::right_intro || (next.pending >= battle_phase::first_result && next.pending <= battle_phase::last_result);
	}

	struct input
	{
		std::uint16_t word = 0;
		bool suppressed = false;
	};

	// A press withheld outside a skippable presentation stays withheld until its own port releases Start.
	inline constexpr input filter(std::uint16_t word, const phase& next, bool previously_suppressed) noexcept
	{
		const bool suppressed = (word & pad_bits::start) && (!permits_skip(next) || previously_suppressed);
		return {static_cast<std::uint16_t>(suppressed ? word & ~pad_bits::start : word), suppressed};
	}

	struct confirmed_input
	{
		std::uint32_t boundary = 0, port = 0;
		std::uint16_t raw = 0, applied = 0;
		phase next{};
		// The input counter the boundary is anchored to and its value after the update, so a counter restart reaching
		// two PCs on different boundaries shows here.
		std::uint32_t counter = 0, counter_after = 0;
		bool counter_restart = false;
	};

	// The confirmed words replace predictions; a withdrawn press produces no Start decision.
	inline std::string describe(const confirmed_input& value)
	{
		if (!(value.raw & pad_bits::start))
			return {};
		return json::object_writer{}
		    .string("type", "start_skip")
		    .integer("boundary", value.boundary)
		    .integer("port", value.port)
		    .boolean("masked", !(value.applied & pad_bits::start))
		    .integer("phase", value.next.pending)
		    .boolean("phase_read", value.next.verified)
		    .integer("scene", value.next.scene)
		    .integer("counter", value.counter)
		    .integer("counter_after", value.counter_after)
		    .boolean("counter_restart", value.counter_restart)
		    .boolean("confirmed", true)
		    .line();
	}
} // namespace pbd::session_start
