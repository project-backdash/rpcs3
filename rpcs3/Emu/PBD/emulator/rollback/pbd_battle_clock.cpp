#include "Emu/PBD/emulator/rollback/pbd_battle_clock.h"

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/rollback/pbd_session_hooks.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"

namespace pbd::session_runtime
{
	void battle_clock_state::enable(u32 version, u64 frequency) noexcept
	{
		m_version = version;
		m_frequency = frequency;
	}

	bool battle_clock_state::take_anchor() noexcept
	{
		if (!m_anchored && g_pbd_restored_timebase_valid)
		{
			m_anchor = g_pbd_restored_timebase;
			m_anchored = true;
		}
		return m_anchored;
	}

	void battle_clock_state::start_at(u64 timebase) noexcept
	{
		if (!enabled() || m_anchored)
			return;
		m_anchor = timebase;
		m_anchored = true;
		m_read_before_anchor = false;
	}

	void battle_clock_state::begin_tick(u32 index) noexcept
	{
		m_tick = index;
		m_frame_started = false;
		m_frame_start_written = false;
	}

	void battle_clock_state::renumber(u32 from, u32 to) noexcept
	{
		if (running())
			m_anchor += time_at(from) - time_at(to);
	}

	u64 battle_clock_state::read(u64 live, bool at_frame_start) noexcept
	{
		if (!take_anchor())
		{
			m_read_before_anchor = true;
			return live;
		}
		m_reads++;
		if (m_tick < 0)
			return m_anchor;
		if (at_frame_start && m_version == 2 && !m_frame_started)
		{
			m_frame_started = true;
			m_frame_samples++;
		}
		return time_at(static_cast<u64>(m_tick) + (m_frame_started ? 1 : 0));
	}

	bool battle_clock_state::write_frame_start(u64 index) noexcept
	{
		be_t<u64> word = time_at(index);
		m_frame_start_written = pbd::guest_memory::access(pbd::game_address::frame_start_time, &word, sizeof(word), true);
		return m_frame_start_written;
	}
} // namespace pbd::session_runtime
