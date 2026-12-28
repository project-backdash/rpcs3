#pragma once

#include "pbd_environment_snapshot.h"
#include <algorithm>
#include <array>

namespace pbd::diagnostic_harness
{
	// Experiments a session reads from its captured configuration. Player builds compile none of them, so every find
	// returns nullptr and the experiments keep their unset values.
#ifdef PBD_DIAGNOSTIC_BUILD
	inline constexpr auto entries = std::to_array<std::string_view>({
		"PBD_TICK_ROUNDTRIP",
		"PBD_TICK_BRANCH_RAW",
		"PBD_TICK_CORRECT_AT",
		"PBD_TICK_CORRECT_DEPTH",
		"PBD_TICK_PREDICT_RAW",
		"PBD_TICK_ROLL_BEGIN",
		"PBD_TICK_ROLL_DELAY",
		"PBD_TICK_ROLL_END",
		"PBD_REPLAY_CONTROL_TEST",
		"PBD_SAVED_FIGHTER_PROBE_INDEX",
		"PBD_SYNC_FRAME_COUNTER",
	});
#else
	inline constexpr std::array<std::string_view, 0> entries{};
#endif
	constexpr bool contains(std::string_view name) noexcept
	{
		return std::find(entries.begin(), entries.end(), name) != entries.end();
	}
	inline const char* find(const configuration::environment& input, std::string_view name) noexcept
	{
		return contains(name) ? input.find(name) : nullptr;
	}
	inline const env::native_char* find_native(const configuration::environment& input, std::string_view name) noexcept
	{
		return contains(name) ? input.find_native(name) : nullptr;
	}
	// Callers outside a running session read the current snapshot.
	inline const char* find(std::string_view name) noexcept
	{
		return find(configuration::current(), name);
	}
	inline const env::native_char* find_native(std::string_view name) noexcept
	{
		return find_native(configuration::current(), name);
	}
} // namespace pbd::diagnostic_harness
