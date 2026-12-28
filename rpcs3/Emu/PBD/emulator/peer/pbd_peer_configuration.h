#pragma once

// How a peer match is set up: what it runs with, its socket and its records.

#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"

namespace pbd::match_bind
{
	struct configuration;
}
namespace pbd::match_settings
{
	struct settings;
}
namespace pbd::configuration
{
	class environment;
}

namespace pbd::session_runtime
{
	struct rollback_engine;
	struct replay_playback;
	struct practice_state;

	// Sets the peer match up and opens its link: from the bind of a held game or, without one, from the switches. Without a
	// bind a game held for its match (PBD_MATCH_STANDBY_CHANNEL) only prepares for one, and without PBD_PEER_ROLE there is
	// no peer.
	void configure_peer(rollback_engine& engine, peer_match& match, const replay_playback& playback, const practice_state& practice,
		const match_bind::configuration* bound = nullptr);

	// The settings put in force: the match as it runs with them, before its link opens.
	void apply_match_settings(rollback_engine& engine, peer_state& peer, const replay_playback& playback, const practice_state& practice,
		const match_settings::settings& from);

	// Without a key anyone who can reach the port could write this match's inputs, so a match starts without one only when
	// its other game runs on this PC.
	void require_peer_key(const pbd::configuration::environment& switches, const peer_state::link_state& link, const peer_endpoint::endpoint& remote);

	// Opens the link's socket, binds it and names the other PC as its target (platform/pbd_peer_socket_setup.cpp).
	void open_peer_socket(const pbd::configuration::environment& switches, peer_state::link_state& link);
} // namespace pbd::session_runtime
