#include "Emu/PBD/emulator/display/pbd_present_pacing.h"

#include "Emu/Cell/timers.hpp"

#include <chrono>
#include <thread>

namespace pbd::present_pacing
{
	u64 cadence::target(u64 ready, u64 latest, u32 period)
	{
		s64 slot = static_cast<s64>(m_slot) + period;
		const s64 at = static_cast<s64>(ready);
		// The first frame, or one far off the grid (a pause, a loading screen, a stall), starts a new rhythm.
		if (!m_slot || at + period < slot || at > slot + period / 2)
		{
			slot = at;
			m_offsets.clear();
		}
		m_offsets.add(static_cast<s32>(at - slot));
		// Recent frames should be ready a margin before their slots: the grid moves later at once when they would not
		// be, earlier by a step while they are.
		const s32 want = m_offsets.percentile(95) + margin_us;
		const s32 move = want > 0 ? want : std::max(want, -decay_us);
		slot += move;
		m_offsets.shift(move);
		m_slot = static_cast<u64>(slot);
		const u64 show = std::max(ready, m_slot);
		return std::min(show, std::max(ready, latest));
	}

	void hold(cadence& rhythm, stats& counts)
	{
		const u64 vblank = frame_vblank_us.exchange(0, std::memory_order_acq_rel);
		const u64 written = frame_written_us.exchange(0, std::memory_order_acq_rel);
		if (!vblank || !written)
			return;
		const u64 now = get_system_time();
		const u64 current = vblank_us.load(std::memory_order_acquire);
		const u32 period = period_us.load(std::memory_order_relaxed);
		counts.paced++;
		counts.after_vblank.add(static_cast<s32>(static_cast<s64>(written) - static_cast<s64>(vblank)));
		counts.to_renderer.add(static_cast<s32>(static_cast<s64>(now) - static_cast<s64>(written)));
		const bool waited_on = current != vblank;
		const u64 until = rhythm.target(now, waited_on ? now : current + period - 1'000, period);
		if (until <= now)
			counts.late++;
		else
		{
			counts.held_us += until - now;
			// Sleep to within a millisecond of the slot, then yield until it: the host's sleep is coarser than that.
			for (u64 at = now; at < until; at = get_system_time())
			{
				if (until - at > 1'500)
					std::this_thread::sleep_for(std::chrono::microseconds(until - at - 1'000));
				else
					std::this_thread::yield();
			}
		}
		const u64 shown = std::max(now, until);
		if (counts.last_shown_us)
			counts.intervals.add(static_cast<s32>(std::min<u64>(shown - counts.last_shown_us, 1'000'000)));
		counts.last_shown_us = shown;
	}
} // namespace pbd::present_pacing
