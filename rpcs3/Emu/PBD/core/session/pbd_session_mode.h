#pragma once

#include "pbd_environment_snapshot.h"

#include <atomic>
#include <filesystem>

// Session modes restrict host controls that would interrupt synchronized execution.
// See docs/design/session-boundaries.md.
namespace pbd::session_mode
{
	namespace detail
	{
		// The game window writes the close on the Qt main thread; the session's per-frame update reads it on the owner thread.
		struct window_state
		{
			std::atomic<bool> closed_by_player{false};
		};
		inline window_state window;

		inline const launch& started() noexcept
		{
			return configuration::current().launch();
		}
	} // namespace detail

	// How the launcher started this game, from the current environment snapshot. A caller that needs one answer for the
	// whole process keeps its own copy.
	inline bool session_requested() noexcept
	{
		return detail::started().session;
	}
	inline bool lobby_set() noexcept
	{
		return detail::started().lobby_set;
	}
	inline bool spectator() noexcept
	{
		return detail::started().spectator;
	}
	inline bool match_standby() noexcept
	{
		return detail::started().match_standby;
	}
	inline bool has_peer_role() noexcept
	{
		return detail::started().peer_role;
	}
	inline bool replay_game() noexcept
	{
		return detail::started().replay_game;
	}
	inline bool session_replay() noexcept
	{
		return detail::started().session_replay;
	}
	inline bool practice_rewind() noexcept
	{
		return detail::started().practice_rewind;
	}
	inline bool spectator_capsule_start() noexcept
	{
		return detail::started().spectator_capsule_start;
	}
	inline bool spectator_paired_start() noexcept
	{
		return detail::started().spectator_paired_start;
	}
	// The session's input sequence or trace (PBD_UPDATE_TAPE, PBD_UPDATE_TRACE) asks for the rollback session.
	inline bool rollback_input() noexcept
	{
		return detail::started().rollback_input;
	}

	// The launcher's game-window contract (PBD_GAME_HOST) and quiet-window switch (PBD_QUIET_WINDOW) as given, for their
	// parsers; nullptr when unset.
	inline const char* game_host_text() noexcept
	{
		const auto& text = detail::started().game_host;
		return text ? text->c_str() : nullptr;
	}
	inline const char* quiet_window_text() noexcept
	{
		const auto& text = detail::started().quiet_window;
		return text ? text->c_str() : nullptr;
	}

	// The folder a test run's ordinary diagnostics go to (PBD_ORDINARY_OUTPUT); empty when none is named.
	inline std::filesystem::path ordinary_output()
	{
		return detail::started().ordinary_output;
	}

	// With the battle clock (PBD_BATTLE_CLOCK set and not 0) the game's GPU timestamps read as zero, so its frame-load
	// measurement is the same on every PC at any correction depth. The first answer holds for the process.
	inline bool gpu_timestamps_constant() noexcept
	{
		static const bool enabled = []
		{
			const auto* clock = pbd::configuration::current().find_native("PBD_BATTLE_CLOCK");
			return clock && *clock && !(clock[0] == '0' && clock[1] == 0);
		}();
		return enabled;
	}

	inline bool active() noexcept
	{
		static const bool value = session_requested();
		return value;
	}

	// PBD_MEASUREMENT=0: the game makes none of the measurements only test runs read. The launcher sets it for every game a
	// player starts; any other value, or none, keeps them. Not cached: a resident return brings a new environment.
	inline bool measured() noexcept
	{
		return detail::started().measured;
	}

	// Offline play and Customize answer for the in-game menu, the second local player's port
	// and Versus. The first answer holds for the process.
	inline bool offline_play() noexcept
	{
		static const bool value = detail::started().offline_play;
		return value;
	}

	inline bool customize() noexcept
	{
		static const bool value = detail::started().customize;
		return value;
	}

	inline bool offline_versus() noexcept
	{
		return offline_play() && !customize();
	}

	// The game window sets this just before it stops the emulator for the player's close, so a lobby set can read that stop
	// as the player leaving the seat; no other stop sets it.
	inline void note_window_closed() noexcept
	{
		detail::window.closed_by_player.store(true, std::memory_order_release);
	}
	inline bool window_closed_by_player() noexcept
	{
		return detail::window.closed_by_player.load(std::memory_order_acquire);
	}
} // namespace pbd::session_mode
