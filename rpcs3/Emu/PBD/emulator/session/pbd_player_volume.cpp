#include "Emu/PBD/emulator/session/pbd_player_volume.h"

#include "Emu/system_config.h"

#include <algorithm>

namespace pbd::player_volume
{
	state_t& state()
	{
		static state_t value;
		return value;
	}

	namespace detail
	{
		int player(state_t& s)
		{
			if (s.player < 0)
				s.player = std::clamp(static_cast<int>(g_cfg.audio.volume.get()), 0, pbd::player_audio::loudest);
			return s.player;
		}
	} // namespace detail

	int get()
	{
		auto& s = state();
		std::lock_guard lock(s.mutex);
		return detail::player(s);
	}

	void mute()
	{
		auto& s = state();
		std::lock_guard lock(s.mutex);
		detail::player(s);
		s.muted = true;
		g_cfg.audio.volume.set(0);
	}

	void restore()
	{
		auto& s = state();
		std::lock_guard lock(s.mutex);
		detail::player(s);
		s.muted = false;
		g_cfg.audio.volume.set(pbd::player_audio::audible_volume(s.player, s.player_muted, false));
	}

	void apply(bool muted)
	{
		if (muted)
			mute();
		else
			restore();
	}

	void set(int value)
	{
		auto& s = state();
		std::lock_guard lock(s.mutex);
		detail::player(s);
		s.player = std::clamp(value, 0, pbd::player_audio::loudest);
		g_cfg.audio.volume.set(pbd::player_audio::audible_volume(s.player, s.player_muted, s.muted));
	}

	snapshot read()
	{
		auto& s = state();
		std::lock_guard lock(s.mutex);
		return {detail::player(s), s.player_muted, s.launcher_revision};
	}

	void set(int volume, bool muted, std::uint32_t revision)
	{
		auto& s = state();
		std::lock_guard lock(s.mutex);
		s.player = std::clamp(volume, 0, pbd::player_audio::loudest);
		s.player_muted = muted;
		s.launcher_revision = revision;
		g_cfg.audio.volume.set(pbd::player_audio::audible_volume(s.player, s.player_muted, s.muted));
	}

	int output()
	{
		auto& s = state();
		std::lock_guard lock(s.mutex);
		// Output can run during hidden preparation, before the game receives the player's configured volume.
		return pbd::player_audio::audible_volume(static_cast<int>(g_cfg.audio.volume.get()), s.player_muted, s.muted);
	}
} // namespace pbd::player_volume
