#pragma once

#include "Emu/PBD/core/peer/pbd_auto_delay.h"
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include <optional>

// The files with which the launcher gives a game held ready its match. The first fields of a pbd-match-bind-1 are always
// there: schema, nativeGeneration, checkpointSha256, emulatorSha256, recipeSha256, setId, seed, and in peer role, session,
// localPort, remotePort and address. The later ones came without a new number. The launcher sends one when the ready report
// announces it, and it stands only beside what it needs:
//
//   field                                  announced by      stands only with
//   spectatorFromStart                     activationAtBind
//   peer.route                             routeAtBind
//   peer.inputDelay, peer.predictionBound  delayAtBind       each other and spectatorFromStart
//   peer.throwBreak                        throwBreakAtBind  spectatorFromStart
//   peer.delayRules                        delayRulesAtBind  inputDelay and predictionBound
//
// pbd-match-bind-2 additionally requires peer.autoDelay (autoDelayAtBind) and a numeric opening delay.
// Version 1 keeps its closed shapes, including for a Custom seat playing against Auto.
namespace pbd::match_bind
{
	inline constexpr std::string_view standby_schema = "pbd-match-standby-1";

	struct identity
	{
		std::uint64_t generation = 0;
		std::string checkpoint, emulator, recipe;
	};
	struct configuration
	{
		std::string set_id, address;
		std::uint32_t seed = 0, role = 0, session = 0, local_port = 0, remote_port = 0;
		// peer.route, "relay" or "direct". Optional: a launcher that learned routeAtBind from ready_text sends it when it
		// knows the route, an older one sends nothing.
		peer_endpoint::route route = peer_endpoint::route::unstated;
		bool activate = false, spectator_from_start = false;
		std::optional<std::uint32_t> prediction_bound, input_delay;
		// The set enables the rule; its lookahead follows the applied delay, including an automatic delay announced later.
		std::optional<bool> throw_break;
		// peer.delayRules from a launcher that learned delayRulesAtBind: a locked set (Ranked), or each seat at its own delay
		// with the other seat's opening delay and this seat's floor. A held game takes these from the bind only.
		struct delay_rule_set
		{
			bool locked = false;
			std::optional<std::uint32_t> opponent;
			std::uint32_t floor = 0;
		};
		std::optional<delay_rule_set> delay_rules;
		std::optional<set_delay::auto_policy> auto_delay;
	};
	json::result<configuration> parse(std::string_view text, const identity& expected);
	std::string ready_text(const identity& value, bool assigned_side_at_bind = false);
	// What the game takes the bind to say, for the launcher to compare with what it wrote.
	std::string bound_text(const identity& value, std::string_view set, const configuration* peer = nullptr);
	bool activates(std::string_view text, const identity& expected, std::string_view set);
} // namespace pbd::match_bind
