#pragma once

// Practice's recording and dummy playback at one boundary. Each part's type holds what its work reads and writes;
// practice_steps hands them out, with the Practice store borrowed for the call.

#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

namespace pbd::session_runtime
{
	// What Practice uses of the run it is played in; it reaches nothing of the rollback behind it.
	struct practice_run
	{
		const bool& in_match;
		const u32& matches;     // the match under way,
		const u32& match_start; // and its first boundary
		const bool online;
		const game_overlay_state& overlay; // the launcher's panel over the game
		const std::filesystem::path& directory;
		const u32& remembered_tick;     // the boundary of the remembered moment,
		const u32& restores;            // and how often a moment was gone back to
		bool& ignore_pad_until_release; // set by whoever used a press that the game must not read too
	};

	// Follows a restart at a wall in the dummy's log: what the camera and the rule for the sides read on the frames after it.
	struct practice_side_log
	{
		practice_sides_log& followed;
		const practice_sides& sides;
		practice_dummy& dummy;
		const bool& frame_advanced;
		const bool& in_match;
		void row(u32 index, u32 after, const char* at, const pbd::game_lifecycle::sides_sample& sample, bool provisional);
		void follow(u32 index);
	};

	// What Practice's settings give the dummy to play: its movement, its recorded actions and the reaction after a contact.
	struct dummy_options
	{
		const pbd::practice::training_mode& training_mode;
		const practice_store::offense_rows& offense;
		const practice_store::defense_rows& defense;
		const bool& offense_off;
		pbd::practice::dummy_move::session_bank& move_bank;
		practice_state::movement_state& movement;
		practice_dummy& dummy;

		bool dummy_available() const;
		bool dummy_all_zero() const;
		void movement_refresh();
		pbd::practice::movement::preset active_movement() const;
		const char* movement_label() const;
		bool movement_alone() const;
		bool move_reactions_on() const;
		bool offense_movement_on() const;
		bool offense_reacts() const;
	};

	// Starts the dummy's playback and picks what each round of it plays.
	struct dummy_playback : dummy_options
	{
		practice_view& view;
		const u32& interval;

		u32 action_interval();
		bool dummy_choose_slot();
		bool choose_reaction_slot();
		void dummy_begin_cycle();
		bool dummy_begin_routine();
		bool dummy_start_playback(u32 index);
	};

	// The playback steps of dummy_word() that end a reaction or start the next cycle.
	struct dummy_word_steps : dummy_playback
	{
		const u32 index;

		void end_routine(const char* reason);
		bool next_cycle();
	};

	// The dummy's get-ups and throw escapes, as Offense's rows set them.
	struct dummy_escapes
	{
		practice_state::reactions_state& reactions;
		const practice_store::offense_rows& offense;
		practice_dummy& dummy;
		const practice_sides& sides;

		void arm_wakeup();
		std::optional<u16> dummy_throw_escape(u32 index);
		std::optional<u16> dummy_wakeup_word(u32 index);
	};

	// The word at the dummy's port when its playback cycle does not give one, and P1's get-up while its controller drives the
	// dummy.
	struct dummy_port : dummy_escapes
	{
		const practice_native_state& game;
		dummy_word_choice& chosen;
		pbd::practice::controls::select_modifier& record_select;
		const pbd::practice::controls::button_map& button_map;
		const bool& boundary_counter_valid;
		const bool& ignore_pad_until_release;
		const game_overlay_state& overlay; // the launcher's panel over the game

		void suspend_dummy_reactions();
		u16 player_dummy_word();
		// None, the player's, or a throw escape's or get-up's.
		std::optional<u16> dummy_word_without_cycle(u32 index);
		u16 recording_wakeup();
	};

	// The contacts of the frame that ran: a hit interrupts the playback, the contacts draw guard and counter hit, and a
	// reaction to them comes due.
	struct contact_watch : dummy_options
	{
		dummy_escapes escapes;
		practice_state::contact_state& contact;
		const bool& frame_advanced;
		const bool& in_match;
		const u32& boundary_counter;
		const bool& boundary_counter_valid;

		void watch_contact(u32 index);
		void guard_frame(const std::array<u32, 2>& contacts, bool hit);
		void update_hit_pause(u32 index, bool hit);
		void interrupt_playback(u32 index);
		void watch_for_reaction(u32 index, const std::array<u32, 2>& contacts, bool hit);
	};

	// The game's Dummy Action while Practice drives the dummy, and the guard it holds while it gets up or moves.
	struct dummy_native_route
	{
		const practice_state& state; // read for dummy_route() alone
		practice_native_state& game;
		practice_dummy& dummy;
		const practice_state::reactions_state& reactions;
		const practice_store::offense_rows& offense;
		const pbd::practice::training_mode& training_mode;
		bool& offense_off;
		const practice_menu_state& menu;
		practice_view& view;
		pbd::practice::lesson::channel& lessons;

		u32 route_dummy(u32 index);
		std::optional<u32> release_dummy_route(u32 index, u32 singleton, u32 page, std::array<be_t<u32>, 2>& actions, bool controlled);
		std::array<u32, 2> dummy_route_actions(bool getup, bool lifted);
		std::optional<u32> apply_dummy_route(u32 index, u32 singleton, std::array<be_t<u32>, 2>& actions, bool driven, bool getup, bool lifted);
		void getup_guard();
	};

	// Each fighter is the other's opponent, as in a fight between the two.
	bool fighters_linked();
	// The dummy's row in the game's table of characters and costumes.
	std::optional<u32> dummy_row();
	// The game's practice options as the player set them, or nothing while they cannot be read.
	std::optional<std::array<u32, pbd::practice::game_option_count>> read_game_options(
		const practice_native_state& game, const practice_state::reactions_state& reactions);
	// The fight under way, which a remembered position and a requested restart belong to.
	pbd::game_lifecycle::scope fight_scope(u32 matches, u32 match_start);

	// Reads both fighters' moves after a frame: the dummy's facing and resting stance, and the capture's move rows.
	struct dummy_move_reader
	{
		const bool& in_match;
		practice_dummy& dummy;
		practice_state::movement_state& movement;
		const practice_state::contact_state& contacts;
		const practice_route_snapshot& route;
		const bool& frame_advanced;
		const practice_completed_words& completed;
		practice_input_capture& inputs;
		const u64& input_frame;

		void read_moves(u32 index);
		void learn_dummy_rest(u32 index, const std::optional<practice_move_sample>& sample);
	};

	// The input capture's rows: the words the ports consumed, and the mark where a new stretch begins.
	struct practice_capture
	{
		practice_input_capture& inputs;
		const practice_completed_words& completed;
		const u64& input_frame;
		practice_state::movement_state& movement; // the moves logged last
		pbd::practice::lesson::channel& lessons;

		void capture_inputs();
		void capture_mark(const char* kind, u32 index);
	};

	// Its references expire with the boundary call.
	struct practice_steps
	{
		practice_run run;
		practice_state& practice;
		ppu_thread& ppu;
		practice_store::memory* practice_memory;
		explicit practice_steps(const boundary& call)
			: run{call.engine.session.in_match, call.engine.session.matches, call.engine.session.match_start, call.match.peer.enabled, call.engine.game_overlay,
				  call.engine.checkpoint.capture_directory, call.playback.takeover.keyframe.index, call.playback.takeover.restore_pass,
				  call.playback.takeover.ignore_pad_until_release},
			  practice(call.practice), ppu(call.ppu), practice_memory(call.practice.store.get())
		{
		}
		dummy_options options()
		{
			return {practice.training_mode, practice.offense, practice.defense, practice.offense_off, practice.move_bank,
				practice.movement, practice.dummy};
		}
		dummy_playback playback()
		{
			return {options(), practice.view, practice.interval};
		}
		dummy_escapes escapes()
		{
			return {practice.reactions, practice.offense, practice.dummy, practice.sides};
		}
		dummy_port port()
		{
			return {escapes(), practice.native, practice.chosen, practice.record_select, practice.button_map,
				practice.boundary_counter_valid, run.ignore_pad_until_release, run.overlay};
		}
		contact_watch contacts()
		{
			return {options(), escapes(), practice.contact, practice.frame_advanced, run.in_match, practice.boundary_counter,
				practice.boundary_counter_valid};
		}
		dummy_native_route native_route()
		{
			return {.state = practice, .game = practice.native, .dummy = practice.dummy, .reactions = practice.reactions,
				.offense = practice.offense, .training_mode = practice.training_mode, .offense_off = practice.offense_off,
				.menu = practice.menu, .view = practice.view, .lessons = practice.lessons};
		}
		dummy_move_reader move_reader()
		{
			return {.in_match = run.in_match, .dummy = practice.dummy, .movement = practice.movement, .contacts = practice.contact,
				.route = practice.native.route, .frame_advanced = practice.frame_advanced, .completed = practice.completed,
				.inputs = practice.inputs, .input_frame = practice.input_frame};
		}
		practice_capture capture()
		{
			return {practice.inputs, practice.completed, practice.input_frame, practice.movement, practice.lessons};
		}
		practice_side_log side_log()
		{
			return {practice.restart.sides, practice.sides, practice.dummy, practice.frame_advanced, run.in_match};
		}

		// What reaches across the parts: starting Offense's routine, a rewind, and the dummy's word for a frame.
		void offense_begin(u32 index);
		void restart_after_restore(u32 from);
		u16 dummy_word(u32 index);
	};
} // namespace pbd::session_runtime
