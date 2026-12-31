#pragma once

#include "Emu/PBD/core/input/pbd_controller_display.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The clip keys and the clip toast in the stock overlay, drawn from the Clips settings and the recorder's last event.
namespace pbd::clips::hud
{
	// The Clips keys until the player's settings say otherwise: NVIDIA Instant Replay's, which most PC players already know.
	inline constexpr char default_save_key[] = "Alt+F10", default_record_key[] = "Alt+F9";

	struct settings
	{
		bool available = false;  // the hardware encoder runs, so the clip keys do something
		bool background = false; // Background recording: the Save clip key has a last part to save
		unsigned seconds = 30;   // the length a saved clip keeps
		std::string save_key = default_save_key, record_key = default_record_key;
		bool operator==(const settings&) const = default;
	};

	// One action's prompt: keyboard keys ("Alt+F10"), or the controller's clip button by name ("Share") or as a glyph token
	// ("{l3}"). A held pad button reads "Hold" first. Empty when the action has no prompt.
	struct keys
	{
		bool pad = false;
		bool hold = false;
		std::string text;
		bool operator==(const keys&) const = default;
	};

	struct legend
	{
		bool shown = false;
		keys save, record;               // the keyboard keys
		keys save_button, record_button; // the clip button of the pad in use: a tap saves, a one-second hold records
		bool operator==(const legend&) const = default;
	};

	// The keyboard keys, plus the controller's clip button while a pad that has one sent the last input.
	legend legend_for(const settings& clips, const controllers::display& device);

	// What stops a recording on the device in use: the pad's clip button while a pad that has one is in use, otherwise the
	// keyboard keys.
	const keys& stop_keys(const legend& shown);

	// Each part borrows text. Keep the original shortcut alive until the last part has been drawn.
	// The keycaps of a keyboard shortcut: "Ctrl+Shift+F11" is Ctrl, Shift and F11.
	std::vector<std::string_view> key_parts(std::string_view text);

	// A clip length as the Clips settings name it: "15 s", "30 s", "1 min", "2 min", "5 min".
	std::string length_text(unsigned seconds);

	// A recording's length as minutes and seconds ("1:42", "60:00"), rounded down to the second.
	std::string duration_text(std::uint64_t ms);

	enum class toast_kind : std::uint8_t
	{
		none,
		clip_saved,
		recording,
		recording_saved
	};

	std::string_view title(toast_kind kind);

	struct toast
	{
		toast_kind kind = toast_kind::none;
		std::uint64_t at_ms = 0;
		std::uint64_t length_ms = 0; // a saved recording's length
		unsigned seconds = 30;       // a saved clip's length, as set when it saved
		std::uint64_t serial = 0;
	};

	// The toast holds 2 s, fading in over 135 ms while it settles 6 units down, then fades out over 250 ms. The recording dot
	// blinks in two steps a second.
	inline constexpr std::uint64_t hold_ms = 2000, fade_in_ms = 135, fade_out_ms = 250, rise = 6;
	// While a watcher's turn in the lobby shows, its band covers the toast's slot (y 118..188
	// over 156..190), so the toast sits this much lower, under the band (y 196..230).
	inline constexpr float turn_drop = 40.f;
	struct frame
	{
		bool shown = false;
		float alpha = 0.f;
		float offset = 0.f; // added to the toast's y
		bool dot = false;
	};
	// `under_turn`: a watcher's turn shows, and the toast settles turn_drop lower.
	frame frame_at(std::uint64_t elapsed_ms, bool under_turn = false);

	// What the recorder's status says just happened: a recording started, a recording saved, or a clip saved.
	struct events
	{
		bool recording = false;
		std::string recorded, saved;
		std::uint64_t started_ms = 0;

		struct result
		{
			toast_kind kind = toast_kind::none;
			std::uint64_t length_ms = 0;
		};
		// The last recording's file and the last file of either kind.
		result update(bool recording_now, std::string_view recorded_now, std::string_view saved_now, std::uint64_t now_ms);
	};

	void publish(const settings& value);
	settings load();
	bool available() noexcept;

	// A new toast replaces the one showing. Only while clips can record here: nothing else reaches the recorder.
	void show(toast_kind kind, std::uint64_t now_ms, std::uint64_t length_ms = 0);
	toast current();

	// The clip toast takes the Practice toast's slot while it shows.
	bool toast_showing(std::uint64_t now_ms);
} // namespace pbd::clips::hud
