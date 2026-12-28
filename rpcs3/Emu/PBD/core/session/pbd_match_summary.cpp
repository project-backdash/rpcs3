#include "Emu/PBD/core/session/pbd_match_summary.h"

#include "Emu/PBD/core/util/pbd_json.h"
#include <algorithm>

namespace pbd::match_summary
{
	void counter::start(std::uint32_t number, std::uint32_t stage_id, std::uint32_t p1, std::uint32_t p2) noexcept
	{
		*this = {};
		active = true;
		game = number;
		stage = stage_id;
		left = p1;
		right = p2;
	}

	void counter::boundary(std::uint32_t index, std::uint64_t now, bool fight) noexcept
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

	void counter::correction(std::uint32_t depth) noexcept
	{
		if (active && depth)
		{
			++depths[std::min(depth, 8u) - 1];
			corrected = true;
		}
	}

	void counter::correction_end(std::uint64_t elapsed) noexcept
	{
		if (active)
			longest_correction_ns = std::max(longest_correction_ns, elapsed);
	}

	void counter::hold(std::uint64_t elapsed) noexcept
	{
		if (active)
		{
			++holds;
			hold_ns += elapsed;
			longest_hold_ns = std::max(longest_hold_ns, elapsed);
		}
	}

	void counter::delay_step(std::uint32_t from, std::uint32_t to) noexcept
	{
		if (!active)
			return;
		++delay_steps;
		delay_min = std::min({delay_min, from, to});
		delay_max = std::max({delay_max, from, to});
	}

	void counter::lead(std::int32_t milliticks) noexcept
	{
		if (active && previous_fight)
		{
			lead_milliticks += milliticks;
			++lead_samples;
		}
	}

	std::string row(const counter& c, facts f, bool completed)
	{
		const auto known = [](std::uint32_t value)
		{
			return value == ~0u ? std::nullopt : std::optional(value);
		};
		const auto decimal = [](json::object_writer& out, std::string_view name, std::optional<double> value)
		{
			if (value)
				out.fixed(name, *value, 6);
			else
				out.null(name);
		};
		const auto count = std::min<std::uint32_t>(f.rtt_count, static_cast<std::uint32_t>(f.rtt.size()));
		std::sort(f.rtt.begin(), f.rtt.begin() + count);
		const auto rtt = [&](std::uint32_t at)
		{
			return count ? std::optional(f.rtt[at]) : std::nullopt;
		};
		const auto fighter = [&](std::uint32_t row)
		{
			return known(row) ? std::to_string(row) : "null";
		};
		std::string writers;
		for (std::uint32_t i = 0; i < f.foreign.writers; ++i)
		{
			if (i)
				writers += ',';
			writers += json::object_writer{}
			               .integer("thread_id", f.foreign.first[i].thread_id)
			               .integer("page", f.foreign.first[i].page)
			               .boolean("guest_thread", f.foreign.first[i].guest)
			               .text();
		}
		const auto zero = !f.automatic ? "not_requested" : !f.zero_allowed ? "refused" :
		                                               f.delay == 0        ? "granted" :
		                                                                     "not_selected";
		json::object_writer out;
		out.integer("schema", 2)
			.integer("game", c.game)
			.boolean("completed", completed)
			.string("build", f.build)
			.integer("stage", known(c.stage))
			.value("fighter_rows", '[' + fighter(c.left) + ',' + fighter(c.right) + ']')
			.integer("fight_ticks", c.ticks)
			.integer("fight_wall_ns", c.ticks ? c.last_ns - c.first_ns : 0)
			.integer("fight_intervals", c.intervals)
			.integer("fight_active_ns", c.active_ns);
		decimal(out, "fight_speed_percent",
			c.active_ns ? std::optional(100.0 * double(c.intervals) * 1e9 / (60.0 * double(c.active_ns))) : std::nullopt);
		out.integer_array("frames_over_20_25_33_ms", c.over)
			.integer_array("corrections_depth_1_to_8_plus", c.depths)
			.integer("longest_corrected_frame_ns", c.longest_corrected_ns)
			.integer("longest_correction_ns", c.longest_correction_ns)
			.value("prediction_holds",
				json::object_writer{}.integer("count", c.holds).integer("total_ns", c.hold_ns).integer("longest_ns", c.longest_hold_ns).text())
			.integer("input_delay", f.delay)
			.string("automatic_zero", zero)
			.integer("rtt_samples", count)
			.integer("rtt_median_us", rtt(count / 2))
			.integer("rtt_p95_us", rtt((count * 95 + 99) / 100 - 1))
			.integer("lead_samples", c.lead_samples);
		decimal(out, "mean_lead_milliticks",
			c.lead_samples ? std::optional(double(c.lead_milliticks) / double(c.lead_samples)) : std::nullopt);
		return out.integer("foreign_first_writes", f.foreign.count)
		    .value("foreign_first_writers", '[' + writers + ']')
		    .integer("opponent_input_delay", f.opponent_delay)
		    .integer("delay_steps", c.delay_steps)
		    .integer("delay_min", std::min(c.delay_min, f.delay))
		    .integer("delay_max", std::max(c.delay_max, f.delay))
		    .integer("peer_delay_mismatch", f.delay_mismatch)
		    .integer("peer_lead_short", f.lead_short)
		    .integer("phase_delay_forced", f.forced)
		    .integer("phase_delay_predrops", f.predrops)
		    .text();
	}
} // namespace pbd::match_summary
