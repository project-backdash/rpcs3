#pragma once

// Upstream files keep these cumulative counters for the session's records. The file named above each group defines and
// counts it, and includes this header so that the declarations and the definitions cannot disagree.

#include "util/types.hpp"

#include <atomic>
#include <string>

// Emu/Cell/lv2/sys_rsx.cpp counts flip completions that found the previous one still set (double_done), owed
// completions that a reset delivered (redelivered), completions past the owed limit (dropped), and the guest's resets
// of the flip bit.
extern std::atomic<u32> g_pbd_flip_double_done, g_pbd_flip_redelivered, g_pbd_flip_dropped, g_pbd_flip_resets;
// These counts and the completions owed now, as one line for the freeze report.
std::string pbd_flip_debug_state();
// A reused game starts its next match with no completion owed from the last one.
void pbd_flip_forget_owed();

// Emu/Cell/Modules/cellAudio.cpp counts host backend callbacks, the ones that got less than they asked for and the
// bytes they lacked, periods skipped because the game had not touched its port buffers in time, and periods enqueued as
// silence because no port held audio.
extern std::atomic<u64> g_pbd_audio_callbacks, g_pbd_audio_underruns, g_pbd_audio_underrun_bytes;
extern std::atomic<u64> g_pbd_audio_time_advances, g_pbd_audio_silence_blocks;
