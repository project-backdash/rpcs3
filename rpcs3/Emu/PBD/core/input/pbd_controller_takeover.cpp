#include "Emu/PBD/core/input/pbd_controller_takeover.h"

#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <mutex>
#include <utility>

namespace pbd::controller_takeover
{
	namespace
	{
		// Confirm a held press only after Player 1 has been quiet since before it began.
		// Raw and mapped Player 1 activity reject duplicate handler listings; another takeover needs a release and cooldown.
		constexpr std::uint64_t confirm_ms = 40, quiet_ms = 300, cooldown_ms = 1000;

		struct shared_notice
		{
			std::mutex mutex;
			notice current;
		};

		shared_notice& state()
		{
			static shared_notice value;
			return value;
		}

		std::string notice_text(const std::string& device)
		{
			return "Controller: " + device;
		}
	} // namespace

	bool enabled()
	{
		namespace mode = pbd::session_mode;
		if (mode::has_peer_role() || mode::lobby_set())
			return false;
		return mode::practice_rewind() || mode::session_replay() || mode::replay_game() || mode::spectator();
	}

	std::optional<device_id> detector::observe(std::uint64_t now_ms, bool player1_active, const std::vector<reading>& others)
	{
		// Player 1 counts as active when watching starts, so a press already under way then never takes over.
		if (player1_active || !m_started)
			m_player1_active_ms = now_ms;
		m_started = true;
		std::map<device_id, pad_state> next;
		std::optional<device_id> chosen;
		for (const auto& pad : others)
		{
			// A pad that left the list is forgotten; listed again, it must be seen released before it can take over.
			const auto found = m_pads.find(pad.id);
			pad_state state = found == m_pads.end() ? pad_state{} : found->second;
			if (!pad.pressed)
			{
				state.released_seen = true;
				state.pressing = false;
			}
			else if (state.released_seen && !state.pressing)
			{
				state.pressing = true;
				state.pressed_since = now_ms;
			}
			if (!chosen && state.pressing && !player1_active && now_ms >= m_cooldown_until && now_ms - state.pressed_since >= confirm_ms &&
				m_player1_active_ms + quiet_ms <= state.pressed_since)
				chosen = pad.id;
			next.emplace(pad.id, state);
		}
		m_pads = std::move(next);
		if (chosen)
		{
			m_cooldown_until = now_ms + cooldown_ms;
			for (auto& entry : m_pads)
				entry.second = {};
			m_player1_active_ms = now_ms;
		}
		return chosen;
	}

	void release_hold::start(std::uint64_t now_ms) noexcept
	{
		m_active = true;
		m_seen = false;
		m_since_ms = now_ms;
	}

	bool release_hold::observe(std::uint64_t now_ms, bool any_pressed) noexcept
	{
		if (!m_active)
			return false;
		if (any_pressed)
		{
			m_seen = true;
			return true;
		}
		if (m_seen || now_ms - m_since_ms >= first_poll_ms)
			m_active = false;
		return m_active;
	}

	void announce_text(std::string text, std::uint64_t now_ms)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		shared.current.text = std::move(text);
		shared.current.until_ms = now_ms + notice_ms;
		++shared.current.serial;
	}

	void announce(const std::string& device, std::uint64_t now_ms)
	{
		announce_text(notice_text(device), now_ms);
	}

	notice current()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.current;
	}

	std::optional<std::string> take_new(std::uint64_t& seen, std::uint64_t now_ms)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		const auto& value = shared.current;
		if (value.serial == seen)
			return std::nullopt;
		seen = value.serial;
		if (value.text.empty() || now_ms >= value.until_ms)
			return std::nullopt;
		return value.text;
	}
} // namespace pbd::controller_takeover
