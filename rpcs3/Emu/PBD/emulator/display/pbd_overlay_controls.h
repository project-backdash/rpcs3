#pragma once

// The launcher's panel over the game, at one boundary: its commands and the controller while it is shown, which holds the
// game.

#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/session/pbd_leave_request.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include "Emu/RSX/Utils/rsx_utils.h"

namespace pbd::session_runtime
{
	// Its references expire with the boundary call.
	struct overlay_controls
	{
		rollback_engine& engine;
		peer_match& match;
		const practice_state& practice;
		ppu_thread& ppu;
		lobby_session lobby;
		confirmed_rows confirmed;
		const u32 index;
		pbd::live_stats::leave_hold& practice_leave;
		bool practice_menu = false;
		pbd::live_stats::leave_hold leave_chord{};

		// keep_peer runs on every pass of the hold and returns false once the session has ended; the caller supplies it with the
		// peer transport.
		replay_control_result run(const auto& keep_peer)
		{
			if (!engine.game_overlay.enabled)
				return replay_control_result::go;
			practice_menu = practice.menu_claimed();

			// Also at every boundary, so the mute ends with the selection even when no local sample follows it at once.
			lobby.selection_audio();

			poll_command();
			if (practice_menu && !match_prompt(engine.game_overlay.panel) && !engine.game_overlay.claim && !engine.game_overlay.ignore_until_release)
				return replay_control_result::go;
			read_pad();
			for (u32 polls = 0; engine.game_overlay.panel.visible || (match.lobby.set && match.lobby.set->complete() && match.lobby.set->healthy()); polls++)
			{
				if (!engine.active.load())
					return replay_control_result::stopped;
				if (!engine.game_overlay.audio_muted)
				{
					pbd::player_volume::mute();
					engine.game_overlay.audio_muted = true;
				}
				if (polls % 20 == 0)
					rsx::set_native_ui_flip();
				if (pbd_emulation_stopping(ppu))
					return replay_control_result::stopped;
				if (!keep_peer())
					return replay_control_result::stopped;
				// The caller's own finish after a stopped result then changes nothing: the first end keeps its reason.
				if (leave_requested())
				{
					// Practice saves its settings in the controls that follow this hold at the same boundary.
					if (practice.enabled && !match.lobby.set)
					{
						engine.session.pending_end = user_stopped;
						break;
					}
					finish(engine, match, user_stopped);
					return replay_control_result::stopped;
				}
				sleep_unlocked(ppu, std::chrono::milliseconds(5));
				poll_command();
				read_pad();
				engine.callback.menu_polled(engine.now_ns());
			}
			// A hidden selection still running keeps the game muted; lobby_session::selection_audio restores it when the selection ends.
			if (engine.game_overlay.audio_muted && !match.lobby.selection_audio_muted)
			{
				pbd::player_volume::restore();
				engine.game_overlay.audio_muted = false;
			}
			// The panel is hidden here. The press that closed it keeps the claim until released, except while a hidden selection
			// (begun by the command that ended this hold) owns the input.
			engine.game_overlay.claim = engine.game_overlay.ignore_until_release && !selection_owns_input();
			if (!engine.active.load())
				return replay_control_result::stopped;
			return replay_control_result::go;
		}

		bool match_prompt(const pbd::game_overlay::snapshot& panel);
		void poll_command();
		void apply_panel(pbd::game_overlay::snapshot&& panel);
		bool emit(std::string_view action);
		void move(s32 direction);
		bool selection_owns_input();
		void read_pad();
		bool leave_requested();
	};
} // namespace pbd::session_runtime
