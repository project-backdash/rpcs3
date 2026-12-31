#pragma once

#include "util/types.hpp"

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class PadHandlerBase;

namespace pbd::pads
{
	struct watch_focus
	{
		bool focused = false;
		u16 withheld = 0, dpad_withheld = 0;

		std::pair<u16, u16> sample(bool active, u16 word, u16 dpad)
		{
			if (!active)
			{
				focused = false;
				return {};
			}
			if (!focused)
			{
				focused = true;
				withheld = word;
				dpad_withheld = dpad;
			}
			withheld &= word;
			dpad_withheld &= dpad;
			return {static_cast<u16>(word & ~withheld), static_cast<u16>(dpad & ~dpad_withheld)};
		}
	};

	struct watch_pad
	{
		watch_focus focus;
		std::pair<u16, u16> last{};

		std::pair<u16, u16> sample(bool connected, bool fresh, std::pair<u16, u16> shown)
		{
			if (!connected)
				*this = {};
			else if (fresh)
				last = focus.sample(true, shown.first, shown.second);
			return last;
		}
	};

	// Spectating (Emu/PBD/core/match/pbd_spectator_ui.h): the watcher's controllers, polled through handler instances of its own
	// (player_handlers, pbd_pad_takeover.h), each read with its handler's default
	// mapping. The session input callback reads the word for the watcher's screen only; the spectator's game ports stay virtual and
	// neutral, so nothing here reaches the watched game.
	class spectator_watch
	{
	public:
		// A reader for a watcher or a held match that may adopt one, never in the VSH; null otherwise.
		static std::unique_ptr<spectator_watch> create();

		// Reads the watcher's controllers while the game window has the focus.
		void poll();
		// Publishes the words the watcher's screen reads: PBD's own controllers' word and the same without the left stick,
		// or 0 while input is not allowed.
		void publish(u16 word, u16 dpad);

	private:
		struct watch_state
		{
			struct family
			{
				std::shared_ptr<PadHandlerBase> handler;
				// The default mapping's name of each button the watcher's screen reads, with its bit in the game's canonical word,
				// and whether it is the left stick's direction.
				struct button
				{
					std::string name;
					u16 bit = 0;
					bool stick = false;
				};
				std::vector<button> buttons;
				std::vector<std::string> devices;
				// What each listed pad showed at its last read with data: a pad with nothing new since (SDL between two of its events)
				// still holds it, so a held button never reads as a release and then as a second press.
				std::map<std::string, watch_pad> held;
			};
			std::vector<family> families;
			bool ready = false;
			// Whether the game window had the focus at the last poll, and the buttons held when it took it, kept out until released.
			watch_focus focus;
			u64 next_poll_ms = 0, next_list_ms = 0;
		};
		void prepare_handlers();
		void update_device_list(u64 now);
		// Every pad's buttons, with the stick and without it.
		std::pair<u16, u16> read_words();
		watch_state m_watch;
	};
} // namespace pbd::pads
