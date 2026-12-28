#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <cstdint>
#include <string>
#include <string_view>

// A standby watcher boots with this PC's start state, proves its clean select at the first boundary and holds until the
// launcher binds it to a set.
namespace pbd::spectator_standby
{
	inline constexpr std::string_view schema = "pbd-spectator-standby-1";
	// Written once the clean start is proved; written instead of a watch when the standby ends unbound or its bind is
	// refused.
	inline constexpr std::string_view ready_file = "spectator-standby.json";
	inline constexpr std::string_view end_file = "spectator-standby-end.json";

	// PBD_SPECTATOR_STANDBY=1, beside PBD_SPECTATOR_CHANNEL and without PBD_MATCH_SEED.
	inline bool requested()
	{
		const char* value = pbd::configuration::current().find("PBD_SPECTATOR_STANDBY");
		return value && std::string_view(value) == "1";
	}

	// The input policy the standby runs with. A set whose manifest names another one is refused at the bind
	// (spectator_input_policy_mismatch), so the launcher compares before it binds.
	struct policy
	{
		bool start_skip = true, exit_gate = true;
		std::uint32_t battle_clock_version = 2, menu_hash_mask = 0;
	};

	inline constexpr const char* keyed_draws_refusal = "spectator_keyed_draws_mismatch";
	inline constexpr const char* input_policy_refusal = "spectator_input_policy_mismatch";

	// Why a set's manifest cannot be watched by a process running `actual`, or null. Keyed draws are a rule that is gone; the
	// launcher still names it, and one that says it was on is refused under its own name. A manifest without a policy (an
	// older source) carries none to compare.
	template <typename Manifest>
	const char* policy_refusal(const policy& actual, const Manifest& manifest)
	{
		if (!manifest.policy_present)
			return nullptr;
		if (manifest.keyed_draws)
			return keyed_draws_refusal;
		if (manifest.start_skip != actual.start_skip || manifest.exit_gate != actual.exit_gate ||
			manifest.battle_clock_version != actual.battle_clock_version || manifest.menu_hash_mask != actual.menu_hash_mask)
			return input_policy_refusal;
		return nullptr;
	}

	struct ready
	{
		std::uint64_t native_generation = 0;
		std::uint32_t owner = 0;
		std::string checkpoint, emulator, recipe;
		policy input;
	};

	std::string ready_text(const ready& value);
} // namespace pbd::spectator_standby
