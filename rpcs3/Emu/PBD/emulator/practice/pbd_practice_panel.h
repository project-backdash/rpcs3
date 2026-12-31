#pragma once

// Practice's pause menu as it opens over the fight and closes again, where its cursor stands, and the sounds and requests it
// queues for the game.

#include "Emu/PBD/emulator/practice/pbd_practice_state.h"

namespace pbd::session_runtime
{
	// What waits to be called in the game: the menu's sounds, in order, and at most one request.
	struct game_call_queue
	{
		std::deque<pbd::practice::native::request>& sounds;
		std::optional<pbd::practice::native::request>& request;
		practice_dummy& dummy; // writes Practice's log
		const u32 index;

		void queue_native(pbd::practice::native::operation kind, u32 value = 0,
			pbd::practice::native::option choice = pbd::practice::native::option::action);
		void queue_sound(pbd::practice::native::sound value);
	};

	struct practice_pause_menu
	{
		practice_menu_state& menu;
		practice_view& view;
		practice_state::pause_state& pause;
		const practice_native_state& native;
		practice_store::memory* memory;
		const pbd::practice::training_mode& training_mode;
		const u32& boundary_counter;
		game_call_queue calls;

		void open_panel();
		void close_panel();
		// Closes the menu and lets the fight resume.
		void resume_native();
		void open_confirm(pbd::practice::confirm_kind kind);
	};

	// What the menu's page, row and open lists put under the pad and the pointer.
	struct menu_cursor
	{
		const practice_menu_state& menu;
		const pbd::practice::training_mode& training_mode;
		const practice_dummy& dummy;
		const practice_store::memory* memory;

		u32 row_count() const;
		u32 row_step(bool down) const;
		std::optional<u32> defense_row(u32 row) const;
		std::optional<u32> focused_slot() const;
		bool frequency_row() const;
		u32 pointer_context() const;
		std::optional<u32> sub_list_opener(u32 row) const;
	};

	// Runs what is queued, while the game stands in the pause Practice asked for.
	struct game_call_runner
	{
		practice_native_state& native;
		practice_pause_menu menu;
		ppu_thread& ppu;
		practice_state::reactions_state& reactions;

		// owned: Practice holds the game's pause. guest_called tells whether any call ran. Stops the run when a stage load
		// began and could not go on.
		std::optional<replay_control_result> run(bool owned, bool& guest_called);

	private:
		bool play_sounds(const pbd::practice::native::owner_view& owner);
		std::optional<replay_control_result> outcome(const pbd::practice::native::request& command,
			const pbd::practice::native::result& result, bool silent);
	};

	// Ends the game a moment after it returns.
	void close_practice_game();
} // namespace pbd::session_runtime
