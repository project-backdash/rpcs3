#pragma once

#include <array>
#include <string_view>

// Replay playback refuses the diagnostic switches listed below unless the run explicitly opts in.
// They can alter guest state or add capture/timing work (pbd_anchor_dump.cpp replay_refuses_test_switches).
namespace pbd::replay_switches
{
	inline constexpr std::string_view opt_in = "PBD_TEST_REPLAY_DIAGNOSTICS";

	// The replay refusal list: a replay never starts with any of these set. PBD_TEST_REPLAY_V2_DIRECT_GAME supplies the
	// file and is not refused.
	inline constexpr std::array<std::string_view, 19> refused{
		"PBD_TEST_ANCHOR_PASTE",
		"PBD_ANCHOR_DUMP",
		"PBD_SESSION_MATCH_SNAPSHOT",
		"PBD_SESSION_DUMP_MATCH",
		"PBD_TICK_PROBE_PAGES",
		"PBD_TICK_PROBE_OUTPUT",
		"PBD_TEST_REPLAY_V2_RECORD_SOURCE",
		"PBD_TEST_STEER_STAGE",
		"PBD_TEST_STAGE_CAMERA_FORCE",
		"PBD_TEST_EARLY_FLUSH",
		"PBD_TEST_SKIP_GUARD_TAINT",
		"PBD_TEST_SKIP_GUARD_MISSING",
		"PBD_TEST_VOICE_CLAIM_DELAY_US",
		"PBD_TEST_VOICE_RENDEZVOUS_US",
		"PBD_TEST_VOICE_RENDEZVOUS_TICK",
		"PBD_TEST_VOICE_DROP_MAIN_STOP",
		"PBD_TEST_FLIP_RESET_DELAY_US",
		"PBD_TEST_RANK_STAKE",
		"PBD_TEST_RANK_PROMOTE",
	};

	// The first refused switch with a non-empty value, or nullptr when there is none or the run opted in (exactly "1").
	// `find` looks a PBD_ name up in the environment snapshot, which holds every name listed here.
	template <typename Find>
	const char* first_refused(Find&& find) noexcept
	{
		if (const char* in = find(opt_in); in && std::string_view(in) == "1")
			return nullptr;
		for (const std::string_view name : refused)
			if (const char* value = find(name); value && *value)
				return name.data();
		return nullptr;
	}
} // namespace pbd::replay_switches
