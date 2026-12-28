#pragma once

#include "pbd_dummy_move_state.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/practice/pbd_practice_store.h"
#include "Emu/PBD/core/practice/pbd_practice_move_list.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/Memory/vm.h"
#include "Emu/System.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::practice::dummy_move
{
	inline bool observing_dummy(const runtime& current) noexcept
	{
		return current.live;
	}
	inline auto take_contacts(runtime& current) noexcept
	{
		return current.contacts.take();
	}
	inline bool can_act_next(const runtime& current, u32 counter) noexcept
	{
		return current.contacts.free_next(counter);
	}
	inline bool controls_dummy(const runtime& current)
	{
		return current.live && current.react_allowed && current.play.active() && current.play.started;
	}
	template <class Consumer>
	void consume_events(runtime& current, Consumer&& consume)
	{
		for (u32 at = 0; at < current.event_count; ++at)
			consume(std::as_const(current.events[at]));
		current.event_count = 0;
	}
	// The dummy's loaded move list can be shown and its moves chosen (Practice's in-game move list).
	inline bool catalog_available(const runtime& current)
	{
		return current.live && current.catalog.has_value();
	}
	// A slot can refresh only while the dummy's move list is live and loaded.
	inline std::optional<u32> catalog_epoch(const runtime& current)
	{
		if (!catalog_available(current))
			return std::nullopt;
		return current.epoch;
	}

	std::optional<std::string_view> picker_move_name(const runtime& current, u32 id);
	// One move of ids as the dummy's input words, written for a dummy on the left; nothing when the loaded list cannot
	// supply one.
	std::optional<std::vector<std::uint16_t>> move_words(const runtime& current, std::vector<u32> ids, u32& rng);
	// The moves of the loaded list as Practice's move list shows them: the game's order, its category titles, each move's
	// name and command in move notation, and whether the dummy can perform it.
	std::vector<move_list_view::row> list_rows(const runtime& current);

	void reset_playback(runtime& current);
	// Contacts belong to the old fight state; an ordinary playback reset does not clear them.
	void reset_on_restart(runtime& current);

	// The word of the move being played for this port, or nothing when none plays there.
	std::optional<std::uint16_t> input(runtime& current, u32 port, bool allowed, bool on_right);

	// The game's own code reports these from inside a frame: a contact it applied, how far the dummy's recovery is, and the
	// start of a move.
	void applied_contact(runtime& current, u32 counter, u32 defender, bool guard);
	void recovery(runtime& current, u32 counter, u32 side, u32 cursor, u32 first);
	void committed(runtime& current, u32 side, u32 counter, u32 move);

	// What Practice knows at a frame boundary.
	struct boundary_state
	{
		bool live = false;          // A Practice fight runs with the dummy on.
		bool react_allowed = false; // Offense's Action After a Hit or Block is on and nothing else drives the dummy.
		bool paused = false;
		bool advanced = false; // The game ran a frame since the last boundary.
		u32 port = 1;          // The dummy's.
		u32 counter = 0;       // The fight's frame counter.
	};
	// The frames of a Dummy Action slot, or nothing for an empty one.
	using recorded_action = std::function<std::optional<std::vector<std::uint16_t>>(u32 slot)>;
	// Once per boundary: reads the dummy's move list when it changed, exchanges it with the launcher's move picker, and
	// prepares and advances the move that answers a contact.
	void boundary(runtime& current, ppu_thread& ppu, gate requested_gate, const boundary_state& now, practice_store::writer* files,
		const recorded_action& recording);
} // namespace pbd::practice::dummy_move
