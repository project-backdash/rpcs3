#pragma once

#include "pbd_environment_snapshot.h"
#include <algorithm>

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
		"PBD_PEER_TRACE_INPUTS",
		"PBD_REPLAY_SYSCALL_TIMING",
		"PBD_PRACTICE_DUMMY_TEST",
		"PBD_PRACTICE_REWIND_TEST",
		"PBD_REPLAY_CONTROL_TEST",
		"PBD_REPLAY_VIEWER_EVENTS",
		"PBD_REPLAY_TAKE_AT",
		"PBD_REPLAY_TAKE_RESUME_MS",
		"PBD_TEST_FREEZE_REMATCH",
		"PBD_TEST_RANK_PROMOTE",
		"PBD_TEST_RANK_STAKE",
		"PBD_SAVED_FIGHTER_PROBE_INDEX",
		"PBD_CUSTOMIZE_TRIAL_ROW",
		"PBD_CUSTOMIZE_TRIAL_OUTPUT",
		"PBD_CUSTOMIZE_TRIAL_PAD",
		"PBD_CHECKPOINT_HOLD_TRIAL",
		"PBD_SYNC_FRAME_COUNTER",
		"PBD_PICK_TRANSITION",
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
#ifdef _WIN32
	inline const wchar_t* find_wide(const configuration::environment& input, std::string_view name) noexcept
	{
		return contains(name) ? input.find_wide(name) : nullptr;
	}
#endif
	inline const env::native_char* find_native(const configuration::environment& input, std::string_view name) noexcept
	{
		return contains(name) ? input.find_native(name) : nullptr;
	}
	// Callers outside a running session read the current snapshot.
	inline const char* find(std::string_view name) noexcept
	{
		return find(configuration::current(), name);
	}
#ifdef _WIN32
	inline const wchar_t* find_wide(std::string_view name) noexcept
	{
		return find_wide(configuration::current(), name);
	}
#endif
	inline const env::native_char* find_native(std::string_view name) noexcept
	{
		return find_native(configuration::current(), name);
	}
} // namespace pbd::diagnostic_harness
