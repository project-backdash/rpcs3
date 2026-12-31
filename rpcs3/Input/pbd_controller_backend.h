#pragma once

#include "Emu/PBD/core/input/pbd_controller_mapper.h"
#include <memory>

namespace pbd::controllers
{
	class backend
	{
		class impl;
		std::unique_ptr<impl> m;

	public:
		explicit backend(const std::string& settings_file, bool standalone = false);
		~backend();
		bool available() const;
		state poll(bool focused, bool typing = false, std::string_view locked = {});
		// Offline Player 2 uses its seated controller, joined with Start and withheld until release.
		// Uses the device reports collected by the preceding poll().
		state poll_second(bool focused);
		// Valid until the next poll.
		const std::string& snapshot() const;
		bool local_lock() const;
		// The player's last controller is a pad that this PC does not see, and it sees no other pad.
		bool controller_asleep() const;
		// The HUD button combines the pads' digital Up before movement filtering and the selected keyboard's Up.
		std::uint16_t dpad() const;
		void publish_buttons();
	};

	// A hidden, parent-bound stream of normalized and raw SDL samples for the launcher (pbd_controller_stream.cpp).
	int run_controller_stream(int argc, char** argv);

	// The keyboard's Up arrow, held in the game window: a watcher without PBD's controllers reads it as the HUD button.
	// The caller checks the window focus.
	bool up_arrow() noexcept;
} // namespace pbd::controllers
