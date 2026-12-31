#include "Emu/PBD/core/display/pbd_live_stats_publisher.h"

#include <bit>

namespace pbd::live_stats
{
	bool fight_pace::observe(std::uint32_t frame, std::uint64_t now_us, bool fighting) noexcept
	{
		if (!fighting || (seen && (previous == 0xffffffffu || frame != previous + 1 || now_us <= last)))
			*this = {};
		if (!fighting)
			return false;
		if (!seen)
		{
			first = frame;
			started = now_us;
			seen = true;
		}
		previous = frame;
		last = now_us;
		const auto elapsed = now_us - started;
		if (elapsed >= 2'000'000)
		{
			// Compare against 90% of 60 Hz without multiplying an unbounded time interval.
			slow = std::uint64_t{frame - first} * 1'000'000 / 54 < elapsed;
			first = frame;
			started = now_us;
		}
		return slow;
	}

	void publisher::configure(const config& c) noexcept
	{
		block& b = *m_block;
		*this = publisher(b); // the owner's own sums and windows start over
#define PBD_LIVE_VALUE(type, name, initial) b.name.store(initial, r);
#include "Emu/PBD/core/display/pbd_live_stats_values.inc"
#undef PBD_LIVE_VALUE
		b.mode.store(c.mode, r);
		b.input_delay.store(c.input_delay, r);
		b.relayed.store(c.relayed ? 1 : 0, r);
		b.generation.fetch_add(1, r);
	}

	void publisher::rtt(std::uint64_t rtt_us) noexcept
	{
		const std::uint32_t v = sat32(rtt_us);
		m_rtt.add(v);
		m_jitter.add(v);
		block& b = *m_block;
		b.rtt_avg_us.store(m_rtt.mean(), r);
		b.rtt_jitter_us.store(m_jitter.value(), r);
		b.rtt_samples.store(sat32(m_rtt.count), r);
	}

	void publisher::boundary() noexcept
	{
		if (++m_depth_window_ticks >= 120)
		{
			m_depth_previous = m_depth_current;
			m_depth_current = 0;
			m_depth_window_ticks = 0;
			m_block->depth_recent.store(m_depth_previous, r);
		}
	}

	void publisher::leave(bool select_held, std::uint32_t hold_ms) noexcept
	{
		m_block->leave_select.store(select_held ? 1u : 0u, r);
		m_block->leave_hold_ms.store(hold_ms, r);
	}

	void publisher::remote_boundary(std::uint32_t boundary, std::uint32_t first, std::uint32_t aligned) noexcept
	{
		constexpr std::uint32_t settle = 64;
		if (!m_remote_seen)
		{
			m_remote_last = boundary;
			m_remote_seen = true;
			return;
		}
		if (boundary <= m_remote_last)
		{
			if (const auto late = m_remote_last - boundary; late < settle)
				m_remote_window |= std::uint64_t{1} << late;
			return;
		}
		const std::uint32_t step = boundary - m_remote_last, settled = (std::min)(step, settle);
		m_loss_total += settled - static_cast<std::uint32_t>(std::popcount(m_skipped >> (settle - settled)));
		m_loss_missed += settled - static_cast<std::uint32_t>(std::popcount((m_remote_window | m_skipped) >> (settle - settled)));
		m_remote_window = (step < settle ? m_remote_window << step : 0) | 1;
		m_skipped = step < settle ? m_skipped << step : 0;
		// The waiting peer advertised first - 1, then resumed at aligned. Neither loss nor delivery occurred in between.
		if (first < aligned && boundary >= aligned && m_remote_last < aligned && boundary - aligned < settle - 1)
		{
			const auto oldest = (std::min)(boundary - first, settle - 1);
			m_skipped |= (~std::uint64_t{0} >> (settle - 1 - oldest)) &
				(~std::uint64_t{0} << (boundary - aligned + 1));
		}
		m_remote_last = boundary;
		if (m_loss_total >= 300)
		{
			m_block->loss_permille.store(sat32(m_loss_missed * 1000ull / m_loss_total), r);
			m_loss_missed = m_loss_total = 0;
		}
	}

	void publisher::restore(std::uint32_t depth) noexcept
	{
		m_depth_current = (std::max)(m_depth_current, depth);
		m_block->depth_recent.store((std::max)(m_depth_current, m_depth_previous), r);
	}

	void publish_end(const char* reason, block& b) noexcept
	{
		b.end_reason.store(reason, std::memory_order_relaxed);
	}
} // namespace pbd::live_stats
