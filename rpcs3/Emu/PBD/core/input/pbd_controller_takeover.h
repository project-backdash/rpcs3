#pragma once

// An unassigned pad can become Player 1 in Practice, replays and spectating. The pad thread rebinds under the pad lock,
// so each sample stays whole; peer sessions are excluded.

#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace pbd::controller_takeover
{
	// Practice, replays and spectating offer takeover.
	bool enabled();

	// Handler number and its device name together identify a pad.
	struct device_id
	{
		std::uint32_t handler = 0;
		std::string device;

		friend bool operator==(const device_id& a, const device_id& b)
		{
			return a.handler == b.handler && a.device == b.device;
		}
		friend bool operator!=(const device_id& a, const device_id& b)
		{
			return !(a == b);
		}
		friend bool operator<(const device_id& a, const device_id& b)
		{
			return std::tie(a.handler, a.device) < std::tie(b.handler, b.device);
		}
	};

	// Candidate readings use the handler's button threshold; stick movement cannot take over.
	struct reading
	{
		device_id id;
		bool pressed = false;
	};

	class detector
	{
	public:
		// player1_active includes buttons and sticks from all configured ports; others contains unassigned candidates.
		std::optional<device_id> observe(std::uint64_t now_ms, bool player1_active, const std::vector<reading>& others);

	private:
		struct pad_state
		{
			bool released_seen = false;
			bool pressing = false;
			std::uint64_t pressed_since = 0;
		};

		std::map<device_id, pad_state> m_pads;
		std::uint64_t m_player1_active_ms = 0, m_cooldown_until = 0;
		bool m_started = false;
	};

	// Withhold buttons and centre sticks until the takeover press is released, so it cannot also act in the game.
	// A silent handler gets first_poll_ms after rebinding to report that press; device enumeration time is excluded.
	inline constexpr std::uint64_t first_poll_ms = 300;

	class release_hold
	{
	public:
		void start(std::uint64_t now_ms) noexcept;

		// True while this poll's input must stay out of the game.
		bool observe(std::uint64_t now_ms, bool any_pressed) noexcept;

		bool active() const noexcept
		{
			return m_active;
		}

	private:
		bool m_active = false, m_seen = false;
		std::uint64_t m_since_ms = 0;
	};

	// The notice a takeover shows: "Controller: <name>" for notice_ms. Practice shows it as its own toast; replays and
	// spectating draw it in the in-game menu's overlay.
	inline constexpr std::uint64_t notice_ms = 2500;

	struct notice
	{
		std::string text;
		std::uint64_t until_ms = 0;
		std::uint64_t serial = 0;
	};

	// The same toast in the caller's own words (offline play's players, pbd_player_seats.h).
	void announce_text(std::string text, std::uint64_t now_ms = steady_ms());
	void announce(const std::string& device, std::uint64_t now_ms = steady_ms());
	notice current();

	// The notice's text once per takeover: `seen` holds the serial the caller showed last.
	std::optional<std::string> take_new(std::uint64_t& seen, std::uint64_t now_ms = steady_ms());
} // namespace pbd::controller_takeover
