#pragma once

#include "util/types.hpp"

#include <atomic>

class ppu_thread;

// What upstream files and the hooks ask of the session and tell it: the stores that go round page protection, the fault
// handler, memory maps, syscalls, the timebase and the pads. A hot path reads one flag with one load. Keep these
// declarations independent of the session's state so the fault handler need not include the whole engine.

extern std::atomic<bool> g_pbd_tick_undo_enabled;
// Reports a store that bypasses page protection (reservation stores and dcbz write through the sudo alias).
void pbd_tick_undo_store(ppu_thread& ppu, u64 address, u32 bytes) noexcept;
// Raised while pages are write-protected for capture, so the fault handler asks the session before the guest's handler.
extern std::atomic<bool> g_pbd_fault_capture_active;
// A fault checks ownership before it can take the capture lock.
static_assert(std::atomic<u64>::is_always_lock_free);
alignas(64) extern std::atomic<u64> g_pbd_fault_bits[16384];
inline bool pbd_fault_page_armed(u32 page) noexcept
{
	return (g_pbd_fault_bits[page >> 6].load(std::memory_order_acquire) & (u64{1} << (page & 63))) != 0;
}
bool pbd_tick_write_fault(u32 addr) noexcept;                             // true: captured or already handled, retry the store
void pbd_tick_pages_remapped(u32 addr, u32 size, bool writable) noexcept; // vm map / unmap / protect replaced host protection
// Raised over the whole of every re-executed frame, from the restore to the entry of the closing live tick.
extern std::atomic<bool> g_pbd_replay_frame;
// Raised while an in-memory replay anchor is live; lifecycle syscalls are counted against it.
extern std::atomic<bool> g_pbd_takeover_anchor_live;
extern std::atomic<u64> g_pbd_takeover_lifecycle_syscalls;
// pbd_takeover_note_syscall stores the code of each lifecycle syscall it counts here.
extern std::atomic<u64> g_pbd_takeover_last_lifecycle_syscall;
void pbd_takeover_note_syscall(u64 code) noexcept;
// What a guest timebase read at `pc` answers: `live`, or the time the battle clock or a journal gives that read.
u64 pbd_tick_timebase(ppu_thread& ppu, u32 pc, u64 live) noexcept;
// The timebase the savestate restored, 0 and invalid when the game was booted (sys_time.cpp); the battle clock anchors on it.
extern u64 g_pbd_restored_timebase;
extern bool g_pbd_restored_timebase_valid;
// When the game and the host pad handlers last read each pad, in steady_clock nanoseconds.
extern std::atomic<s64> g_pbd_pad_getdata_ns[2];
extern std::atomic<s64> g_pbd_pad_poll_ns;
// PBD_JIT_COPY16, read once: the unrolled copy loops (PPUTranslator.cpp), which the object names list.
bool pbd_jit_copy16_enabled();
