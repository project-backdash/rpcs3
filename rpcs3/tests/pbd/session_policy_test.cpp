#include "pbd_test.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_names.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"

#include "Emu/PBD/core/session/pbd_session_policy.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

using pbd::test::check;

namespace
{
	template <typename Launch>
	concept has_implicit_sites = requires(Launch launch) { pbd::session_policy::replay_presentation_of(launch); };
	static_assert(!has_implicit_sites<pbd::session_policy::description>);

	using fields = std::map<std::string, std::string>;

	pbd::session_policy::description launch(const fields& values)
	{
		return pbd::session_policy::read([&](const char* key) -> const char*
			{
				const auto found = values.find(key);
				return found == values.end() ? nullptr : found->second.c_str();
			});
	}
} // namespace

PBD_TEST(PbdSessionPolicy, OnlyTheDirectPolicySkipsReplayDrawsAndWithholdsExactly)
{
	using pbd::session_policy::replay_presentation_of;
	// A friend room, a lobby set, its held game and its hidden preparation, with stage sync and the loading gate on or off.
	for (const fields& direct : {fields{{"PBD_SESSION_POLICY", "direct-v1"}},
			 fields{{"PBD_SESSION_POLICY", "direct-v1"}, {"PBD_SET_CHANNEL", "set"}},
			 fields{{"PBD_SESSION_POLICY", "direct-v1"}, {"PBD_MATCH_STANDBY_CHANNEL", "standby"}},
			 fields{{"PBD_SESSION_POLICY", "direct-v1"}, {"PBD_PREPARE_FOR", "lobby"}},
			 fields{{"PBD_SESSION_POLICY", "direct-v1"}, {"PBD_SET_CHANNEL", "set"}, {"PBD_SESSION_STAGE_SYNC", "0"}, {"PBD_SESSION_EXIT_GATE", "0"}}})
	{
		const auto replay = replay_presentation_of(launch(direct), pbd::supported_game::session_sites);
		check(std::vector<std::uint32_t>(replay.skips.begin(), replay.skips.end()) == std::vector<std::uint32_t>{0x158d6c, 0x260d44, 0x2649a8, 0x268778});
		check(replay.player_draw_gate && replay.stage_camera_gate && replay.withhold_exact);
	}
	// The diagnostic route, and a policy name that is refused, take skips, gates and withholding from their own switches.
	for (const fields& other : {fields{}, fields{{"PBD_SET_CHANNEL", "set"}}, fields{{"PBD_SESSION_POLICY", "direct-v2"}},
			 fields{{"PBD_SESSION_POLICY", "Direct-v1"}}})
	{
		const auto replay = replay_presentation_of(launch(other), pbd::supported_game::session_sites);
		check(replay.skips.empty() && !replay.player_draw_gate && !replay.stage_camera_gate && !replay.withhold_exact);
	}
}

PBD_TEST(PbdSessionPolicy, AFightSkipAppliesOnlyWhileARoundIsBeingFought)
{
	using pbd::supported_game::fight_tick;
	for (const std::uint32_t scene : {16u, 17u})
	{
		check(fight_tick(scene, 5, 5), "the fight's update ran and runs next");
		check(!fight_tick(scene, 4, 5), "the tick that starts the round still ran the intro");
		check(!fight_tick(scene, 5, 6), "the tick that decides the round already has the result pending");
		for (const std::uint32_t other : {0u, 3u, 4u, 6u, 12u, 37u})
			check(!fight_tick(scene, other, other), "loading, the intros and the results are not the fight");
	}
	for (const std::uint32_t scene : {0u, 2u, 8u, 12u, 15u, 18u, 44u})
		check(!fight_tick(scene, 5, 5), "a scene that is not a battle");
}

PBD_TEST(PbdSessionPolicy, ThePolicyAppliesToTheExecutableItIsGiven)
{
	pbd::executables::session_sites other{};
	other.replay_draws.fill(0x1000);
	other.fight_draws.fill(0x2000);
	const auto replay = pbd::session_policy::replay_presentation_of(launch({{"PBD_SESSION_POLICY", "direct-v1"}}), other);
	check(replay.skips.front() == 0x1000 && replay.fight_skips.back() == 0x2000);
}

PBD_TEST(PbdSessionPolicy, FightSkipsAreEmittedWithTheReplaySkipsAndOnlyForTheDirectPolicy)
{
	using namespace pbd::session_policy;
	const auto direct = replay_presentation_of(launch({{"PBD_SESSION_POLICY", "direct-v1"}}), pbd::supported_game::session_sites);
	check(std::vector<std::uint32_t>(direct.fight_skips.begin(), direct.fight_skips.end()) ==
		  std::vector<std::uint32_t>{0x95d94, 0xc24c8, 0x1118e0, 0x158cbc, 0x1ec6fc, 0x1eed14, 0x26097c, 0x260b70, 0x262ccc, 0x2898c4});
	// A fight skip is never also an unconditional replay skip: the gate would not be asked for it.
	for (const std::uint32_t entry : direct.fight_skips)
		check(std::ranges::find(direct.skips, entry) == direct.skips.end(), "an entry is in one list");
	// The gates judge only a draw the list leaves out.
	for (const std::uint32_t gated : {pbd::supported_game::session_sites.player_draw, pbd::supported_game::session_sites.stage_camera_draw})
		check(std::ranges::find(direct.skips, gated) != direct.skips.end());
	check(replay_presentation_of(launch({}), pbd::supported_game::session_sites).fight_skips.empty());
}

PBD_TEST(PbdSessionPolicy, AdmissionOwnsEnvironmentAndPreservesModeValidation)
{
	fields ambient{{"PBD_SESSION_POLICY", "direct-v1"}, {"PBD_SET_CHANNEL", "set"}, {"PBD_SESSION_STAGE_SYNC", ""}};
	unsigned reads = 0;
	const pbd::configuration::environment input(pbd::configuration::names, [&](std::string_view key) -> const char*
		{
			++reads;
			const auto it = ambient.find(std::string(key));
			return it == ambient.end() ? nullptr : it->second.c_str();
		});
	check(reads == pbd::configuration::names.size());
	ambient.clear();
	check(input.find("PBD_SESSION_STAGE_SYNC") && !*input.find("PBD_SESSION_STAGE_SYNC"));
	check(!input.find("PBD_SESSION_EXIT_GATE"));
	const auto admitted = pbd::session_policy::read([&](const char* name)
		{
			return input.find(name);
		});
	check(admitted.direct() && admitted.stage_sync && admitted.exit_gate);
	check(reads == pbd::configuration::names.size());
#ifndef PBD_DIAGNOSTIC_BUILD
	check(pbd::diagnostic_harness::entries.empty(), "a player build knows no switch of a diagnostic build");
#endif
	check(!pbd::diagnostic_harness::find(input, "PBD_SESSION_POLICY"));
}

PBD_TEST(PbdSessionPolicy, AdmissionRetainsInvalidValuesForTheExistingParsers)
{
	const std::array<std::string_view, 2> keys{"PBD_SESSION_POLICY", "PBD_SESSION_EXIT_GATE_LAG"};
	const pbd::configuration::environment invalid(keys, [](std::string_view key)
		{
			return key == "PBD_SESSION_POLICY" ? "unknown" : "-1";
		});
	const auto mode = pbd::session_policy::read([&](const char* name)
		{
			return invalid.find(name);
		});
	check(mode.selected == pbd::session_policy::mode::invalid);
	check(std::string_view(invalid.find("PBD_SESSION_EXIT_GATE_LAG")) == "-1");
	check(!pbd::session_policy::recipe_number(false, L"-1", 8, 1, 60));
	check(pbd::session_policy::recipe_number(true, L"-1", 8, 1, 60) == 8);
}
