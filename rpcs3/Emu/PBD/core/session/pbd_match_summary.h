#pragma once

#include "Emu/PBD/core/session/pbd_foreign_writes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::match_summary
{
	enum class append_result
	{
		unwritten,
		partial,
		complete
	};

	// On the writer thread. Only a known zero-byte failure permits another append. Once the row is
	// complete, retry just the flush. A partial or uncertain write must never replay the row.
	template <typename Append, typename Sync>
	bool store_row(Append append, Sync sync)
	{
		constexpr unsigned attempts = 3;
		for (unsigned i = 0; i < attempts; ++i)
		{
			const auto result = append();
			if (result == append_result::unwritten)
				continue;
			if (result != append_result::complete)
				return false;
			for (unsigned flush = 0; flush < attempts; ++flush)
				if (sync())
					return true;
			return false;
		}
		return false;
	}

	// Owner-thread counters only. Re-entering a boundary after a correction never counts a second frame.
	struct counter
	{
		bool active = false, seen = false, previous_fight = false, corrected = false;
		std::uint32_t last_boundary = 0, game = 0, stage = ~0u, left = ~0u, right = ~0u;
		std::uint64_t ticks = 0, first_ns = 0, last_ns = 0, previous_ns = 0, intervals = 0, active_ns = 0;
		std::array<std::uint64_t, 3> over{};
		std::array<std::uint64_t, 8> depths{};
		std::uint64_t longest_corrected_ns = 0, longest_correction_ns = 0, holds = 0, hold_ns = 0, longest_hold_ns = 0;
		std::int64_t lead_milliticks = 0;
		std::uint64_t lead_samples = 0;
		// This seat's delay changes during the game, and the lowest and highest delay they passed through.
		std::uint32_t delay_steps = 0, delay_min = ~0u, delay_max = 0;

		void start(std::uint32_t number, std::uint32_t stage_id, std::uint32_t p1, std::uint32_t p2) noexcept;
		void boundary(std::uint32_t index, std::uint64_t now, bool fight) noexcept;
		void correction(std::uint32_t depth) noexcept;
		void correction_end(std::uint64_t elapsed) noexcept;
		void hold(std::uint64_t elapsed) noexcept;
		void delay_step(std::uint32_t from, std::uint32_t to) noexcept;
		void lead(std::int32_t milliticks) noexcept;
	};

	struct facts
	{
		std::uint32_t delay = 0;
		bool automatic = false, zero_allowed = false;
		std::array<std::uint32_t, 128> rtt{};
		std::uint32_t rtt_count = 0;
		std::string_view build;
		foreign_writes::snapshot foreign;
		// Per-seat delay: the other seat's opening delay (absent with one shared delay). A locked set's counts of reports of
		// another delay and of short leads, and the push model's dropped samples, are this session's totals so far.
		std::optional<std::uint32_t> opponent_delay;
		std::uint32_t delay_mismatch = 0, lead_short = 0, forced = 0, predrops = 0;
	};

	// Only called after the game. RTT uses the session's existing last-128 sample ring, not a second fight-time sampler.
	std::string row(const counter& c, facts f, bool completed);
} // namespace pbd::match_summary
