#pragma once

#include "Emu/PBD/core/util/pbd_json.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::session_health
{
	class activity
	{
		std::uint32_t published = 0;
		std::uint64_t advanced_ns = 0;
		bool seen = false;

	public:
		std::string_view observe(std::uint32_t through, std::uint64_t now, bool battle, bool paused, bool recovering) noexcept;
	};

	inline constexpr std::uint64_t pulse_ns = 1'000'000'000;

	// Quiet time counts only while the game is free to run; pauses, parked standby and an open menu hold it.
	class quiet_clock
	{
		std::uint64_t m_from = 0, m_observed = 0;
		bool m_held = false;

	public:
		void observe(bool paused, bool parked, bool menu, std::uint64_t now) noexcept;
		bool held() const noexcept
		{
			return m_held;
		}
		// Quiet since the latest callback exit, end of a hold or resumption of observations.
		std::uint64_t since(std::uint64_t last_callback) const noexcept
		{
			return std::max(last_callback, m_from);
		}
	};

	// Only recent valid input is evidence that a stall is local.
	inline constexpr std::uint64_t peer_silence_us = 10'000'000;
	// Without path recovery the opponent has the same minute as the in-fight input hold.
	inline constexpr std::uint64_t receiver_silence_us = 60'000'000;
	inline constexpr bool receiver_silent(std::uint64_t heard, std::uint64_t now) noexcept
	{
		return heard && now >= heard && now - heard >= receiver_silence_us;
	}

	struct stall_facts
	{
		bool idle = false;          // the owner is outside the boundary call
		bool battle = false;        // the last published boundary was in a battle scene
		bool held = false;          // paused, parked or in the in-game menu (quiet_clock)
		bool boundary_seen = false; // the owner has left at least one boundary call
		std::uint64_t quiet_from_ns = 0, now_ns = 0;
		std::uint64_t peer_heard_us = 0, now_us = 0; // the other PC's last valid input; 0 when never heard or not watched
	};

	// A game stopped in its own code: in battle and outside the boundary call, with no boundary for stall_ns while the
	// other PC is still heard.
	bool stalled(const stall_facts& facts) noexcept;

	inline constexpr std::size_t snapshot_bytes = 4096, header_bytes = 31;
	using page = std::array<char, snapshot_bytes>;
	struct progress
	{
		std::uint32_t game_number;
		std::array<std::uint32_t, 2> round_wins;
		bool operator==(const progress&) const = default;
	};
	bool valid(const progress& value) noexcept;
	// The progress field of a health row; none when the round count is missing or impossible.
	pbd::json::object_writer progress_fields(const std::optional<progress>& value);
	// One row of session-health.jsonl and the text of the snapshot page. `network` is the state of the link as JSON; without
	// a link there is none, and no progress either.
	std::string health_row(std::uint64_t sequence, std::string_view state, std::uint64_t idle_ms,
		const std::optional<std::string>& network, const std::optional<progress>& round);
	std::uint32_t checksum(std::string_view payload) noexcept;

	// One allocated page is overwritten in place. The checksum lets an external reader reject a torn observation.
	std::optional<page> snapshot(std::string_view payload) noexcept;
} // namespace pbd::session_health
