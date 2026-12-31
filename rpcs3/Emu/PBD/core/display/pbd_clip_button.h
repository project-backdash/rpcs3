#pragma once

#include "Emu/PBD/core/input/pbd_controller_mapper.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// The controller button that saves and records clips: which one it is, when it counts as pressed and what the prompts call it.

namespace pbd::clips
{
	enum class action
	{
		none,
		save,
		record
	};
	// A tap saves once, on release. A one-second hold starts or stops recording and saves nothing.
	struct gesture
	{
		bool armed = false, down = false, held = false;
		std::uint64_t since = 0;
		action update(bool pressed, std::uint64_t now_ms);
	};

	// A raw choice can share a gameplay action. Select, Start and the touchpad keep their system jobs.
	enum class pad_source
	{
		capture,
		home,
		raw
	};
	struct pad_button
	{
		pad_source source = pad_source::capture;
		unsigned index = 0;
	};
	pad_button parse_pad_button(std::string_view text);

	// What raw button `index` does on this controller, one controllers::bit per job: the jobs the player taught it, or those
	// the device layout gives it when the player taught it none. A job the player taught another button is not the layout's.
	std::uint32_t jobs_of(const controllers::layout& defaults, const controllers::layout& taught, unsigned index);

	// Whether a button with these jobs reaches the game as Select or Start. The touchpad does, and in a match Home.
	bool reaches_select_or_start(std::uint32_t jobs, bool versus);

	// One sample of a controller, as the clip button reads it.
	struct pad_report
	{
		const controllers::raw_state& raw;
		const controllers::layout& defaults;             // SDL's mapping or the Sony layout
		const controllers::layout& taught;               // what the player taught this controller type (padLayouts)
		std::uint32_t buttons = 0;                       // the logical buttons after both
		bool misc1 = false;                              // SDL's MISC1, which no default game button uses
		bool versus = false;                             // a match, where Home is the game's Start
		std::optional<controllers::binding> misc1_input; // the pad input SDL reads as MISC1, when its mapping names one
	};
	// A MISC1 button the player taught a game job (Select on the Share button) does that job and saves nothing.
	bool misc1_free(const controllers::layout& taught, const std::optional<controllers::binding>& misc1_input);
	bool pressed(const pad_button& choice, const pad_report& pad);

	// Outside Versus, Home opens Settings unless an available recorder owns that button.
	bool home_opens_menu(const pad_button& choice, const controllers::layout& defaults, const controllers::layout& taught, bool versus, bool available);

	// The buttons a controller has for clips, as SDL reports the device.
	struct pad_buttons
	{
		std::string_view family; // the controller as detected: "playstation", "xbox", "switch", "steamdeck"
		bool misc1 = false;      // SDL's MISC1, free of any game job the player taught it (misc1_free)
	};

	// The clip button's name as the in-game prompts show it; empty when the controller has none, so prompts show only
	// keys.
	std::string prompt_name(const pad_button& choice, const pad_buttons& pad, const controllers::layout& defaults,
		const controllers::layout& taught, bool versus);

	// A controller press saves or records whether or not the window has focus; a held game or a hidden window does
	// nothing.
	bool pad_press_counts(bool can_show, bool parked, bool window_shown);
} // namespace pbd::clips
