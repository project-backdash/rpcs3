#pragma once

// The lobby set's part of one boundary: the launcher's commands, what the lobby shows over the game, the hidden selection
// and the start of a set. Two PCs without a set have the wait for the other PC and its Leave from here too.

#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

namespace pbd::session_runtime
{
	// One boundary's view of the lobby (boundary::lobby). Its references expire with the boundary call.
	struct lobby_session
	{
		rollback_engine& engine;
		peer_match& match;
		const std::unique_ptr<pbd::spectator::local_channel>& watched;
		ppu_thread& ppu;

		void finish(u32 reason) noexcept
		{
			session_runtime::finish(engine, match, reason);
		}
		profile_steps profiles() noexcept
		{
			return {engine.session, engine.direct_match, match.lobby, match.peer.enabled, watched};
		}
		// Ends the session for a fault that no contract_error names, with its name in the log. The end record keeps
		// guard_failed: the launcher treats a reason it does not know as another kind of end.
		void fail(const char* fault);

		// The set channel's commands: poll_command reads one at a fresh boundary, wait_end while a peer wait holds.
		// poll_command returns true when the command started the next game or set. The rows since the last game's end belong
		// to it, and the caller publishes them. wait_end returns true when the session has ended.
		[[nodiscard]] bool poll_command();
		bool wait_end();
		bool play_on_past(const std::string& error);
		void log_ignored_fields(const pbd::set_channel::command& command);
		void display_command(const pbd::set_channel::command& command);
		void menu_command(const pbd::set_channel::command& command);

		// What the lobby shows over the game.
		void publish_vs_cards(u32 scene);
		void publish_set_notices(u32 scene);
		void publish_game_overlay();

		// The Leave of a wait for the other PC.
		pbd::session_wait::leave_kind session_wait_leave();
		void leave_session_wait(u32 boundary);

		void selection_audio();
		pbd::select_timer::view select_view();

		// Whether a menu the player has open keeps the game at its first boundary until it is closed: the in-game selection
		// takes the controller after it.
		bool selection_waits_for_menu() const;

		// The set's start at its first boundary; true when the session ended instead.
		bool start_set();
		void prepare_clean_start(pbd::lobby_set::clean_start& clean, u32& counter);
		bool accept_selection();
	};
} // namespace pbd::session_runtime
