#include "Emu/PBD/core/display/pbd_held_presentation.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <string_view>

namespace pbd::held_presentation
{
	purpose requested(const char* replay, const char* match, const char* set, const char* preselect) noexcept
	{
		const auto named = [](const char* value)
		{
			return value && *value;
		};
		const auto on = [](const char* value)
		{
			return value && std::string_view(value) == "1";
		};
		const bool replaying = on(replay), fighting = named(match) || (named(set) && on(preselect));
		if (replaying && fighting)
			return purpose::conflict;
		if (replaying)
			return purpose::replay;
		return fighting ? purpose::match : purpose::none;
	}

	std::uint64_t lifecycle::elapsed() const noexcept
	{
		return 1 + static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
					   std::chrono::steady_clock::now() - m_origin)
						   .count());
	}

	bool lifecycle::open(std::uint64_t boundary) noexcept
	{
		if (m_phase.load(std::memory_order_acquire) != phase::loading)
			return false;
		m_boundary.store(boundary, std::memory_order_relaxed);
		auto expected = phase::loading;
		return m_phase.compare_exchange_strong(expected, phase::playing, std::memory_order_release);
	}

	void lifecycle::rearm() noexcept
	{
		m_picture = 0;
		m_audio = 0;
		m_boundary = 0;
		m_mixed = false;
		m_parked = false;
		m_wait_vs = true;
		m_watching = false;
		m_given = false;
		m_phase.store(m_purpose == purpose::none ? phase::disabled : phase::holding, std::memory_order_release);
	}

	bool lifecycle::can_show() const noexcept
	{
		const auto value = m_phase.load(std::memory_order_acquire);
		return value == phase::disabled || value == phase::playing;
	}

	bool lifecycle::bound(purpose use, bool wait_for_vs) noexcept
	{
		if (use != m_purpose || use == purpose::none || use == purpose::conflict)
			return false;
		auto expected = phase::holding;
		if (m_phase.load(std::memory_order_acquire) != expected)
			return false;
		// Only the thread that binds the game writes this, before rendering can see the loading phase.
		m_wait_vs.store(wait_for_vs, std::memory_order_release);
		if (!m_phase.compare_exchange_strong(expected, phase::loading, std::memory_order_acq_rel))
			return false;
		give();
		return true;
	}

	void lifecycle::play(std::uint64_t boundary) noexcept
	{
		// A matched game's boundary 0 still carries the checkpoint's character-select image.
		if (!waits_for_vs())
			open(boundary);
	}

	bool lifecycle::play_image(const pbd::frame_presentation::frame_tag_queue::record& token, std::uint64_t epoch, bool image) noexcept
	{
		if (!waits_for_vs() || !image)
			return false;
		const bool known = token.live && token.verified() && token.session_epoch == epoch;
		// A surface can recover after either load, even during the fight.
		const bool versus_screen = token.scene == supported_game::scene::pre_vs_load || token.scene == supported_game::scene::vs_screen ||
			token.scene == supported_game::scene::post_vs_load || token.scene == supported_game::scene::pre_battle_load ||
			supported_game::battle_scene(token.scene);
		return known && versus_screen && open(token.boundary);
	}

	void lifecycle::picture(bool visible) noexcept
	{
		if (visible && m_phase.load(std::memory_order_acquire) == phase::playing)
		{
			std::uint64_t empty = 0;
			m_picture.compare_exchange_strong(empty, elapsed(), std::memory_order_release);
		}
	}

	bool lifecycle::hold_audio() const noexcept
	{
		return active() && (m_phase.load(std::memory_order_acquire) != phase::playing ||
							   !m_picture.load(std::memory_order_acquire));
	}

	void lifecycle::audio(float gain) noexcept
	{
		if (!active() || hold_audio())
			return;
		m_mixed_gain.store(gain, std::memory_order_relaxed);
		m_mixed.store(true, std::memory_order_release);
	}

	void lifecycle::submitted(bool signal) noexcept
	{
		if (!awaiting_audio())
			return;
		const float gain = m_mixed_gain.load(std::memory_order_acquire);
		if (gain > 0.0f && !signal)
			return;
		m_gain.store(gain, std::memory_order_relaxed);
		std::uint64_t empty = 0;
		m_audio.compare_exchange_strong(empty, elapsed(), std::memory_order_release);
	}

	bool lifecycle::ready() const noexcept
	{
		return m_phase.load(std::memory_order_acquire) == phase::playing &&
		       m_picture.load(std::memory_order_acquire) && m_audio.load(std::memory_order_acquire);
	}

	void lifecycle::swapped() noexcept
	{
		if (active())
			m_swaps.fetch_add(1, std::memory_order_release);
	}

	void lifecycle::end() noexcept
	{
		m_watching = false;
		if (active())
			m_phase.store(phase::ended, std::memory_order_release);
	}

	bool standing_by(const lifecycle& held) noexcept
	{
		const auto& switches = pbd::configuration::current();
		const auto named = [&](const char* name)
		{
			const char* value = switches.find(name);
			return value && *value;
		};
		const auto on = [&](const char* name)
		{
			const char* value = switches.find(name);
			return value && std::string_view(value) == "1";
		};
		return !held.given() && (named("PBD_MATCH_STANDBY_CHANNEL") || named("PBD_LOCAL_STANDBY_CHANNEL") ||
									on("PBD_REPLAY_STANDBY") || on("PBD_SPECTATOR_STANDBY"));
	}

	lifecycle& output() noexcept
	{
		static lifecycle value([]
			{
				const auto& switches = pbd::configuration::current();
				const auto online = requested(switches.find("PBD_REPLAY_STANDBY"), switches.find("PBD_MATCH_STANDBY_CHANNEL"),
					switches.find("PBD_SET_CHANNEL"), switches.find("PBD_LOBBY_PRESELECT"));
				const char* local = switches.find("PBD_LOCAL_STANDBY_CHANNEL");
				if (!local || !*local)
					return online;
				return online == purpose::none ? purpose::local : purpose::conflict;
			}());
		return value;
	}
} // namespace pbd::held_presentation
