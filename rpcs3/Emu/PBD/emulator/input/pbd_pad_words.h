#pragma once

#include "Emu/PBD/core/input/pbd_input_taps.h"
#include "util/types.hpp"

#include <array>
#include <optional>

// This PC's controllers as the game's 16-bit word (pbd_pad_bits.h), read from the host rather than through the game, so
// they still answer while the game is paused.

struct Pad;

// One port's report as the word, the left stick folded into the directions. `own` is a once-per-frame reader's view of this
// PC's controller (held now and tapped since its previous read) and stands in for the report's buttons, which also hold
// the taps kept for the game's next read. Empty for any other pad or reader.
u16 pbd_report_word(const Pad& pad, std::optional<u16> own) noexcept;

// The first connected controller on the two ports; 0 without one (Emu/Cell/Modules/pbd_pad_words.cpp).
u16 pbd_local_pad_word() noexcept;
// The same for one reader that reads it once per frame: a button tapped since that reader's previous read reads as held.
u16 pbd_local_pad_word(pbd::input_taps::reader reader) noexcept;
// The same without waiting for the pad lock, for the game window's thread; empty while the lock is held.
std::optional<u16> pbd_local_pad_word_try() noexcept;
// Both controllers, read under one pad lock.
std::array<u16, 2> pbd_replay_pad_words() noexcept;
// Both controllers' D-pad with the left stick left out, for the HUD button, which never reads a stick.
u16 pbd_replay_dpad_word() noexcept;

// A watcher's own controllers, whose game ports stay neutral; 0 outside spectating, without the window focus, or with no
// pad (Input/pbd_pad_spectator.cpp).
u16 pbd_spectator_pad_word() noexcept;
// The same with the left stick left out of the directions: the HUD button reads D-pad Up from it.
u16 pbd_spectator_dpad_word() noexcept;
