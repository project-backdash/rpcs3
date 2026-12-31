#pragma once

#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

// What the in-game Settings menu, on the game window's thread, and the game's and the renderer's threads tell each other. The
// game only learns that the menu holds the controller; each request is a signal the other side takes once.
namespace pbd::settings_menu
{
	struct menu_signals
	{
		std::atomic<bool> claim{false};
		std::atomic<pad_bits::word> closing{0};
		std::atomic<bool> showing{false};
		std::atomic<bool> pointer_captured{false};
		std::atomic<bool> open_requested{false};
		std::atomic<bool> top_open_requested{false};
		std::mutex controls_mutex;
		std::optional<std::string> controls_device;
		std::atomic<bool> practice_pause_requested{false};
		std::atomic<bool> practice_resume_requested{false};
		// Steady-clock milliseconds of the overlay's last composed frame. While the game presents nothing (a paused replay, a
		// held boundary) the window asks for UI-only flips so the menu still appears and moves.
		std::atomic<std::uint64_t> composed_ms{0};
	};
	namespace detail
	{
		inline menu_signals shared;
	}

	// The window and the overlay set these directly.
	std::atomic<bool>& claim() noexcept;
	std::atomic<bool>& showing() noexcept;
	std::atomic<bool>& pointer_captured() noexcept;
	std::atomic<std::uint64_t>& composed_ms() noexcept;

	// The full controller claim. A close hands back everything except the buttons down on that read.
	bool claimed() noexcept;
	void release_pad(pad_bits::word held) noexcept;
	pad_bits::word closing_buttons() noexcept;
	pad_bits::word legacy_pad_mask(bool menu_open = false) noexcept;
	pad_bits::word still_down(pad_bits::word held) noexcept;

	struct pad_sample
	{
		pad_bits::word word;
		bool owned;
	};

	// A pad read can straddle the window thread taking the controller or releasing the closing press.
	inline pad_sample sample_pad(pad_bits::word (*read)() noexcept) noexcept
	{
		const bool before = claimed();
		const auto word = read();
		const bool owned = before || claimed();
		return {word, owned};
	}

	// Whether the claim blanks a port the session writes: only in Practice, whose ports carry this PC's controller.
	// Elsewhere ports carry recorded input, and blanking would desync a replay or fault a watch.
	bool blanks_port(bool claimed, bool practice, std::uint32_t port, bool dummy_playing) noexcept;

	// The menu is on screen.
	bool shown() noexcept;

	// A pointer press made in the menu owns its release too, so the release never becomes a mouse-bound game input.
	bool pointer_owned() noexcept;

	// Practice's Settings row asks the window to open the menu; the window polls for it.
	void request_open() noexcept;
	bool take_open_request() noexcept;

	// A pad's PS / Home / Guide button opens the top level as Esc does, the way the consoles
	// open their own menu, so a pad player reaches Start recording and Return to Launcher without the keyboard.
	void request_top_open() noexcept;
	bool take_top_open_request() noexcept;

	// Customize has no stock pause menu. Claim its fresh Start press before the guest reads it, then keep that press for
	// the menu's normal release gate. A Start that closes the menu cannot queue another open while the claim is held.
	void customize_start(bool customize, pad_bits::word held, pad_bits::word& previous) noexcept;

	// Offline play's Button setup: the Controls page alone, on that controller's own layout.
	void request_controls_open(std::string device);
	std::optional<std::string> take_controls_open_request();

	// Esc over Practice's fight: Practice pauses as START does and opens its own menu on the Settings category under this one,
	// so closing Settings leaves the game paused where the player came from.
	void request_practice_pause() noexcept;
	bool take_practice_pause() noexcept;

	// Closing a menu that Esc opened on its top level (Return to Game): the Practice pause menu Esc opened under it resumes the
	// fight, as START there would.
	void request_practice_resume() noexcept;
	bool take_practice_resume() noexcept;
} // namespace pbd::settings_menu
