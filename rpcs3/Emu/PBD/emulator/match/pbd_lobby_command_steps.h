#pragma once

#include "Emu/PBD/emulator/match/pbd_lobby_session.h"

// One command of the launcher's lobby set channel: the next game of the set, a rematch or the next set.
namespace pbd::session_runtime
{
	struct lobby_command_steps : lobby_session
	{
		const pbd::set_channel::command& command;
		const bool next_set;
		const pbd::set_channel::manifest& manifest;
		// The result the command follows, as the caller saw it: the channel can fail at any moment, after which the driver
		// no longer hands it out.
		const pbd::lobby_set::sealed_game_result sealed;
		bool repick = false;
		u32 counter = 0;
		std::optional<pbd::hidden_selection::tables> tables;
		lobby_command_steps(lobby_session session, const pbd::set_channel::command& request, bool restart_set,
			const pbd::lobby_set::sealed_game_result& result)
			: lobby_session(session), command(request), next_set(restart_set), manifest(match.lobby.channel->identity()), sealed(result) {}
		// True when the next game or set started.
		bool run();
		bool accept_continuation();
		bool prepare_selection();
		bool prepare_repick();
		bool record_continuation_prefix();
	};
} // namespace pbd::session_runtime
