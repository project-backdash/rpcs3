#pragma once

// The player's volume, which every host mute restores to, so a change made during a mute is what comes back; one lock
// covers both.

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_player_audio.h"

#include <mutex>

namespace pbd::player_volume
{
	struct state_t
	{
		std::mutex mutex;
		int player = -1;
		bool muted = false;
		bool player_muted = []
		{
			const char* settings = pbd::configuration::current().find("PBD_GAME_SETTINGS_JSON");
			return pbd::player_audio::startup_muted(settings ? settings : "");
		}();
		std::uint64_t launcher_revision = 0;
	};

	state_t& state();

	namespace detail
	{
		// The configured volume the first time anything asks. The launcher writes the player's volume into the config before the
		// game starts, and every mute asks here before it writes 0, so the muted 0 is never taken for the player's choice.
		int player(state_t& s);
	} // namespace detail

	int get();
	void mute();
	void restore();

	// The mutes that are decided afresh at every boundary (replay speed and pause, spectator catch-up) pass their current answer.
	void apply(bool muted);

	// The player's choice: heard at once unless a host mute is on, in which case the mute's end brings it in.
	void set(int value);

	struct snapshot
	{
		int volume;
		bool muted;
		std::uint64_t revision;
	};

	snapshot read();

	// A single authenticated command changes both choices under the same lock as temporary host mutes.
	void set(int volume, bool muted, std::uint32_t revision);
	int output();
} // namespace pbd::player_volume
