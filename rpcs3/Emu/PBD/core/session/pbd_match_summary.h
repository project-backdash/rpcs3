#pragma once

#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/session/pbd_foreign_writes.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::match_summary
{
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

		void start(std::uint32_t number, std::uint32_t stage_id, std::uint32_t p1, std::uint32_t p2) noexcept
		{
			*this = {};
			active = true;
			game = number;
			stage = stage_id;
			left = p1;
			right = p2;
		}

		void boundary(std::uint32_t index, std::uint64_t now, bool fight) noexcept
		{
			if (!active || (seen && index <= last_boundary))
				return;
			if (seen && previous_fight && now >= previous_ns)
			{
				const auto elapsed = now - previous_ns;
				if (corrected)
					longest_corrected_ns = std::max(longest_corrected_ns, elapsed);
				// Round intros and K.O. animation are not slow fight frames.
				if (fight)
				{
					++intervals;
					active_ns += elapsed;
					over[0] += elapsed > 20'000'000;
					over[1] += elapsed > 25'000'000;
					over[2] += elapsed > 33'000'000;
				}
			}
			if (fight)
			{
				if (!ticks)
					first_ns = now;
				++ticks;
				last_ns = now;
			}
			seen = true;
			last_boundary = index;
			previous_ns = now;
			previous_fight = fight;
			corrected = false;
		}

		void correction(std::uint32_t depth) noexcept
		{
			if (active && depth)
			{
				++depths[std::min(depth, 8u) - 1];
				corrected = true;
			}
		}
		void correction_end(std::uint64_t elapsed) noexcept
		{
			if (active)
				longest_correction_ns = std::max(longest_correction_ns, elapsed);
		}
		void hold(std::uint64_t elapsed) noexcept
		{
			if (active)
			{
				++holds;
				hold_ns += elapsed;
				longest_hold_ns = std::max(longest_hold_ns, elapsed);
			}
		}
		void delay_step(std::uint32_t from, std::uint32_t to) noexcept
		{
			if (!active)
				return;
			++delay_steps;
			delay_min = std::min({delay_min, from, to});
			delay_max = std::max({delay_max, from, to});
		}
		void lead(std::int32_t milliticks) noexcept
		{
			if (active && previous_fight)
			{
				lead_milliticks += milliticks;
				++lead_samples;
			}
		}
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
	inline std::string row(const counter& c, facts f, bool completed)
	{
		const auto number = [](auto value)
		{
			return std::to_string(value);
		};
		// JSON decimals keep their dot even when the user's process locale uses a comma.
		const auto decimal = [](double value)
		{
			std::array<char, 64> text{};
			const auto converted = std::to_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed, 6);
			return std::string(text.data(), converted.ptr);
		};
		const auto known = [&](std::uint32_t value)
		{
			return value == ~0u ? std::string("null") : number(value);
		};
		const auto count = std::min<std::uint32_t>(f.rtt_count, static_cast<std::uint32_t>(f.rtt.size()));
		std::sort(f.rtt.begin(), f.rtt.begin() + count);
		std::string histogram;
		for (const auto depth : c.depths)
		{
			if (!histogram.empty())
				histogram += ',';
			histogram += number(depth);
		}
		std::string writers;
		for (std::uint32_t i = 0; i < f.foreign.writers; ++i)
		{
			if (i)
				writers += ',';
			writers += "{\"thread_id\":" + number(f.foreign.first[i].thread_id) + ",\"page\":" + number(f.foreign.first[i].page) +
			           ",\"guest_thread\":" + (f.foreign.first[i].guest ? "true" : "false") + "}";
		}
		const auto zero = !f.automatic ? "not_requested" : !f.zero_allowed ? "refused" :
		                                               f.delay == 0        ? "granted" :
		                                                                     "not_selected";
		return "{\"schema\":2,\"game\":" + number(c.game) + ",\"completed\":" + (completed ? "true" : "false") +
		       ",\"build\":" + json::quoted(f.build) + ",\"stage\":" + known(c.stage) + ",\"fighter_rows\":[" + known(c.left) + "," + known(c.right) +
		       "],\"fight_ticks\":" + number(c.ticks) + ",\"fight_wall_ns\":" + number(c.ticks ? c.last_ns - c.first_ns : 0) +
		       ",\"fight_intervals\":" + number(c.intervals) + ",\"fight_active_ns\":" + number(c.active_ns) +
		       ",\"fight_speed_percent\":" + (c.active_ns ? decimal(100.0 * double(c.intervals) * 1e9 / (60.0 * double(c.active_ns))) : "null") +
		       ",\"frames_over_20_25_33_ms\":[" + number(c.over[0]) + "," + number(c.over[1]) + "," + number(c.over[2]) +
		       "],\"corrections_depth_1_to_8_plus\":[" + histogram + "],\"longest_corrected_frame_ns\":" + number(c.longest_corrected_ns) +
		       ",\"longest_correction_ns\":" + number(c.longest_correction_ns) + ",\"prediction_holds\":{\"count\":" + number(c.holds) +
		       ",\"total_ns\":" + number(c.hold_ns) + ",\"longest_ns\":" + number(c.longest_hold_ns) + "},\"input_delay\":" + number(f.delay) +
		       ",\"automatic_zero\":" + json::quoted(zero) + ",\"rtt_samples\":" + number(count) +
		       ",\"rtt_median_us\":" + (count ? number(f.rtt[count / 2]) : "null") +
		       ",\"rtt_p95_us\":" + (count ? number(f.rtt[(count * 95 + 99) / 100 - 1]) : "null") +
		       ",\"lead_samples\":" + number(c.lead_samples) + ",\"mean_lead_milliticks\":" +
		       (c.lead_samples ? decimal(double(c.lead_milliticks) / double(c.lead_samples)) : "null") +
		       ",\"foreign_first_writes\":" + number(f.foreign.count) + ",\"foreign_first_writers\":[" + writers + "]" +
		       ",\"opponent_input_delay\":" + (f.opponent_delay ? number(*f.opponent_delay) : "null") + ",\"delay_steps\":" + number(c.delay_steps) +
		       ",\"delay_min\":" + number(std::min(c.delay_min, f.delay)) + ",\"delay_max\":" + number(std::max(c.delay_max, f.delay)) +
		       ",\"peer_delay_mismatch\":" + number(f.delay_mismatch) + ",\"peer_lead_short\":" + number(f.lead_short) +
		       ",\"phase_delay_forced\":" + number(f.forced) + ",\"phase_delay_predrops\":" + number(f.predrops) + "}";
	}
} // namespace pbd::match_summary
