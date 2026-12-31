// What the emulator's hooks ask of the session while a tick runs: to save a page before a write changes it, and the time
// that the game's main thread reads.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_undo_capture.h"
#include "Emu/IdManager.h"

using namespace pbd::session_runtime;

std::atomic<bool> g_pbd_tick_undo_enabled{false};

// Read once, so every object of a run agrees.
bool pbd_jit_copy16_enabled()
{
	static const bool on = []
	{
		const char* v = pbd::configuration::current().find("PBD_JIT_COPY16");
		return v && v[0] == '1';
	}();
	return on;
}

u64 pbd::rollback_session::gpu_elapsed_time(ppu_thread& ppu, u64 measured) const noexcept
{
	// GPU time from the GCM timer thread would prune effects on one peer only and shift the shared rand() stream, so it
	// occupies no logical time in a battle-clock frame.
	return ppu.id == pbd::supported_game::main_ppu_id && m_engine && m_engine->battle_clock.version() == 2 ? 0 : measured;
}

u64 pbd::rollback_session::tick_timebase(ppu_thread& ppu, u32 pc, u64 live) noexcept
{
	if (ppu.id == pbd::supported_game::main_ppu_id && m_engine && m_engine->battle_clock.enabled())
		return m_engine->battle_clock.read(live, pc == pbd::supported_game::frame_start_clock);
	if (ppu.id != pbd::supported_game::main_ppu_id || !m_engine || !m_engine->active.load())
		return live;
	return diagnostic_hooks::repeat_timebase(*m_engine, pc, live);
}

void pbd::rollback_session::tick_undo_store(ppu_thread& ppu, u64 address, u32 bytes) noexcept
{
	if (ppu.id != pbd::supported_game::main_ppu_id || !m_engine || !m_engine->active.load(std::memory_order_relaxed))
		return;
	undo_capture{m_engine->writes, m_engine->checkpoint.ring, *m_playback}.store(address, bytes);
}

// The whole of every re-executed frame, not only its input update, so the frame's draw tasks are skipped too: a depth-d
// correction skips all d frames.
std::atomic<bool> g_pbd_replay_frame{false};

// The pad readers stamp these in every build; a diagnostic build reports their age with each sampled input.
std::atomic<s64> g_pbd_pad_getdata_ns[2]{};
std::atomic<s64> g_pbd_pad_poll_ns{};

bool pbd::rollback_session::tick_write_fault(u32 p) noexcept
{
	if (!m_engine)
		return false;
	// The first replay page can fault before the boundary finishes arming the rest.
	undo_capture{m_engine->writes, m_engine->checkpoint.ring, *m_playback}.write_fault(p);
	return true;
}

void pbd::rollback_session::tick_pages_remapped(u32 addr, u32 size, bool writable) noexcept
{
	if (m_engine)
		m_engine->writes.remapped(addr, size, writable);
}

bool pbd_tick_write_fault(u32 addr) noexcept
{
	if (!g_fxo->is_init<pbd::rollback_session>())
		return false;
	return g_fxo->get<pbd::rollback_session>().tick_write_fault(addr >> 12);
}

void pbd_tick_pages_remapped(u32 addr, u32 size, bool writable) noexcept
{
	// The caller has changed the page flags. Either the first protection sees them, or this sees that it has begun.
	std::atomic_thread_fence(std::memory_order_seq_cst);
	if (!g_pbd_fault_capture_active.load(std::memory_order_seq_cst) || !g_fxo->is_init<pbd::rollback_session>())
		return;
	g_fxo->get<pbd::rollback_session>().tick_pages_remapped(addr, size, writable);
}

void pbd_tick_undo_store(ppu_thread& ppu, u64 address, u32 bytes) noexcept
{
	if (ppu.id != pbd::supported_game::main_ppu_id || !g_fxo->is_init<pbd::rollback_session>())
		return;
	g_fxo->get<pbd::rollback_session>().tick_undo_store(ppu, address, bytes);
}

u64 pbd_tick_timebase(ppu_thread& ppu, u32 pc, u64 live) noexcept
{
	if (ppu.id != pbd::supported_game::main_ppu_id || !g_fxo->is_init<pbd::rollback_session>())
		return live;
	return g_fxo->get<pbd::rollback_session>().tick_timebase(ppu, pc, live);
}
