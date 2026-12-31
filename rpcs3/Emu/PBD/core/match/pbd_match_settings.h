#pragma once

#include "Emu/PBD/core/peer/pbd_auto_delay.h"
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"

#include <cstdint>
#include <optional>
#include <string>

namespace pbd::configuration
{
	class environment;
}
namespace pbd::match_bind
{
	struct configuration;
}

// What one online match runs with, read once from its source and checked once.
namespace pbd::match_settings
{
	struct settings
	{
		// The match itself. A game started for its match reads these from its switches; a held game takes them from its bind
		// file, because its switches were written for its boot, before it had a match.
		std::uint32_t role = 0, session = 0, local_port = 0, remote_port = 0;
		std::string address; // empty: this PC
		std::string set_id;  // of the bind, whose key the match uses; empty: the first key's
		peer_endpoint::route route = peer_endpoint::route::unstated;
		std::optional<std::uint32_t> max_prediction; // empty: as far as the checkpoint ring reaches
		// Automatic: the game measures the path and decides. Neither: no delay from the first tick, as in a scripted run.
		bool automatic_delay = false;
		std::optional<std::uint32_t> input_delay;
		// Only a launcher-negotiated Auto number has a policy for later decisions.
		std::optional<set_delay::auto_policy> auto_delay;
		// A manually locked set (Ranked), or each seat at its own: the other seat's opening delay and the lowest one
		// this seat may change to.
		bool delay_locked = false;
		std::optional<std::uint32_t> opponent_delay;
		std::uint32_t delay_floor = 0;
		bool throw_break = false;

		// The process's own, from its switches: the same for every match a held game plays.
		std::uint32_t arrival_delay = 0; // PBD_PEER_DELAY: ticks before an arrived input is used, without use_arrived
		bool use_arrived = true;
		std::uint64_t wait_ns = 10'000'000;
		bool live = false, scripted_pad = false;
		bool key_required = false;
		bool allow_auto_zero = false;
		std::uint32_t fight_start = 0;
		bool read_back_restores = false;
	};

	struct read_result
	{
		std::optional<settings> value;
		const char* error = nullptr; // the first refusal, when there is no value
	};

	// `bound`: the bind of a held game, or null for a game started for its match.
	read_result read(const configuration::environment& switches, const match_bind::configuration* bound);
} // namespace pbd::match_settings
