#pragma once

#include "Emu/PBD/core/input/pbd_controller_mapper.h"

namespace pbd::controllers
{
	struct display
	{
		bool active = false;
		std::string family = "playstation";
		std::string device;
		std::array<std::string, count> keys{};
		std::array<std::string, count> bindings{};
		std::string button_type;
		// This controller's clip button as the prompts name it ("Share", "{l3}"; pbd::clips::prompt_name), empty without one.
		std::string clip_button;
		bool operator==(const display&) const = default;
	};
	display device_display(std::string device, bool active);
	void publish(display value);
	display read_display();
	bool display_active() noexcept;
	std::uint64_t display_revision() noexcept;
	// Offline play's two players, each as its own controller shows its buttons (inactive without one), so Versus prompts
	// each player in the glyphs or keys of the controller that player holds.
	void publish_players(std::array<display, 2> value);
	std::array<display, 2> read_players();
	// Prompts describe the physical input before gameplay attack remaps. A taught input consumes its old job, just as
	// the mapper does; unknown raw controls retain their button, axis or hat number instead of claiming a face glyph.
	std::array<std::string, count> prompt_bindings(const layout& defaults, const layout& taught);
	std::vector<std::string> prompt_tokens(std::string_view token, const display& d);

	// The label a glyph token takes on `d` (a key, a letter plate), or nothing where the PlayStation sprite stands.
	std::string glyph_label(std::string_view token, const display& d);

	// Where each attack sits in the controller's face diamond, as taught; nothing for controllers without a diamond.
	std::optional<std::array<std::uint8_t, 4>> attack_face_positions(const display& d);
} // namespace pbd::controllers
