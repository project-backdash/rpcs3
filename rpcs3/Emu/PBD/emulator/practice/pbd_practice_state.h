#pragma once

// Practice's state: its menus, the dummy and its options.

#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"
#include "Emu/PBD/emulator/practice/pbd_practice_pause.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/emulator/practice/pbd_practice_input_capture.h"
#include "Emu/PBD/emulator/practice/pbd_practice_dummy_state.h"
#include "Emu/PBD/emulator/practice/pbd_practice_memory.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_state.h"
#include "Emu/PBD/core/practice/pbd_practice_guard.h"
#include "Emu/PBD/core/practice/pbd_practice_input_delay.h"
#include "Emu/PBD/core/practice/pbd_practice_move_list.h"
#include "Emu/PBD/core/practice/pbd_practice_punish.h"
#include "Emu/PBD/emulator/customs/pbd_costume_select.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/core/practice/pbd_movement_observation.h"
#include "Emu/PBD/core/practice/pbd_movement_sequence.h"
#include "Emu/PBD/core/practice/pbd_practice_button_map.h"
#include "Emu/PBD/core/practice/pbd_practice_chords.h"
#include "Emu/PBD/core/practice/pbd_practice_game_pause.h"
#include "Emu/PBD/core/practice/pbd_practice_menu.h"
#include "Emu/PBD/core/practice/pbd_practice_mouse.h"
#include "Emu/PBD/core/practice/pbd_practice_streak.h"
#include "Emu/PBD/emulator/practice/pbd_practice_commands.h"
#include "Emu/PBD/emulator/game/pbd_fighter_side.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"

namespace pbd::test
{
	struct local_fight_fixture;
}

namespace pbd::session_runtime
{
	// The game's own screen that a native call opened over the fight.
	enum practice_native_screen : u32
	{
		screen_none = 0,
		screen_command_list = 1,
		screen_character_select = 2,
		screen_stage_load = 3
	};
	// What the pointer can act on. A menu page is its own number; each thing open over the menu has a range of its own, to
	// which the page (or the set editor's group) is added where one is shown below it.
	enum practice_pointer_scope : u32
	{
		pointer_take_question = 48,
		pointer_dropdown = 128,
		pointer_sub_dropdown = 192,
		pointer_question = 256,
		pointer_move_list = 320,
		pointer_set_editor = 384
	};
	static_assert(pbd::practice::categories::count <= pointer_take_question);
	// The fighters' move entries (other only for the capture file), read once per Practice boundary next to the screen
	// sides; empty when unreadable. The dummy's resting stances are learned from them.
	struct practice_move_sample
	{
		u32 entry = 0, other = 0;
		u64 identity = 0;
	};
	// What the overlay draws, with the notice on it.
	struct practice_view : pbd::practice::snapshot
	{
		// The notice in toast stays until this moment.
		session_clock::time_point notice_until{};

		// Every Practice notice goes through these: a new one replaces the one showing, and publish clears it once its
		// time is up.
		void show_notice(std::string text, session_clock::duration shown_for)
		{
			toast = std::move(text);
			notice_until = session_clock::now() + shown_for;
		}
		void show_notice_until(std::string text, session_clock::time_point until)
		{
			toast = std::move(text);
			notice_until = until;
		}
		void expire_notice(session_clock::time_point now)
		{
			if (now > notice_until)
				toast.clear();
		}
	};
	// Which side of the screen each fighter is on. Written by read alone, once per boundary and before that boundary's input conversion.
	struct practice_sides
	{
		// Both fighters' camera-projected screen sides. Empty when the read was refused (loading, a tie, no match,
		// unverified code).
		std::optional<pbd::fighter_side::screen_sides> projected;
		// The sides the game converts both fighters' directions with on the next frame, read at the
		// same moment. Preferred over the projection, which is refused on most boundaries.
		std::optional<pbd::fighter_side::input_sides> input;
		// Each fighter's last side that was read, for a boundary where neither reading answers.
		std::array<std::optional<pbd::practice::movement::screen_side>, 2> last{};

		void read(ppu_thread& ppu);
		// The side the game converts that fighter's next directions with (fighter 0 is P1, fighter 1 the dummy); the camera
		// projection stands in only when that side could not be read.
		std::optional<pbd::practice::movement::screen_side> of(u32 fighter) const;
		// The dummy's side for converting relative words; without a reading the last side stands, and before any the right.
		pbd::practice::movement::screen_side dummy() const;
	};
	// Written by completed_input alone: both ports' words of the last tick, with the sides they were read with. They are
	// pending until the frame observation takes them; a restart or a restore drops them.
	struct practice_completed_words
	{
		bool pending = false;
		u32 index = 0;
		std::array<u16, 2> words{};
		std::array<std::optional<pbd::practice::movement::screen_side>, 2> sides{};
	};
	// Written by the frame observation alone, from the frames that ran. A restart or a rewind forgets it, and a remembered
	// moment brings the combos and the health back.
	struct practice_findings
	{
		pbd::practice::history_tracker history{};
		// Each attacker's latest combo for Attack Info (P1's attacks, then P2's).
		std::array<pbd::practice::combo_tracker, 2> combos{};
		// The contact each attacker's latest damage belonged to.
		std::array<std::optional<s64>, 2> combo_impacts{};
		std::array<u32, 2> health_previous{};
		bool health_valid = false;
		// The life each attacker took on this frame, without the wall's part.
		std::array<u32, 2> dealt{};
		// P1's wavedashes and backdash cancels, for the movement streak pop-up.
		pbd::practice::streak::tracker streak{};
		// The gap after a blocked attack of the dummy's, for the punish pop-up.
		pbd::practice::punish::watch punish{};
		std::optional<pbd::practice::native::punish_owner> punish_word;
		// The readings the frame log has: it gets each one once in a session.
		std::array<std::array<u32, 2>, 2> reported_revisions{};

		bool changed(u32 side, u32 reading, u32 calculated) noexcept
		{
			const std::array revisions{reading, calculated};
			if (reported_revisions[side] == revisions)
				return false;
			reported_revisions[side] = revisions;
			return true;
		}
	};
	// The log of the walls a stage offers restarts at: the fight last surveyed (one per stage load), whether its line was
	// written, and the attempts and the wait while its walls could not be read yet.
	struct practice_wall_survey
	{
		pbd::game_lifecycle::scope scope{};
		bool reported = false;
		u32 attempts = 0, wait = 0;
	};
	// The log of the sides after a restart at a wall: that restart, the rows written for it and whether the first one is
	// due.
	struct practice_sides_log
	{
		u64 request = 0;
		u32 target = 0, logged = 0;
		bool armed = false, provisional = false;
	};

	// The pause menu: its focus, dropdowns, questions and move list.
	struct practice_menu_state
	{
		bool open = false;
		// Esc opened the in-game Settings menu over the fight: the pause menu opens under it on its Settings category.
		bool on_settings = false;
		// The open pause menu is the one Esc opened under the in-game menu; that menu's Return to Game resumes the fight.
		bool by_escape = false;
		// Menu-only state: an open dropdown on the focused row (and its highlighted option). It does not touch the dummy
		// engine until a choice is confirmed.
		bool dropdown_open = false;
		// The open dropdown shows a list of its own, opened from one of its options (Action After a Hit or Block's Recording:
		// the recorded Dummy Actions). Circle goes back to the first list.
		bool dropdown_sub = false;
		// Practice's in-game move list, open over the menu to choose a Defense slot's move or
		// Offense's Action After a Hit or Block moves.
		pbd::practice::move_list_view::state move_list{};
		// The loaded move list the slots' next moves were read from; another one
		// reads them again.
		u32 slot_moves_epoch = ~0u;
		// Menu-only state: a Yes / No question over the list (Restore Defaults, Character Selection, Stage Selection, Exit
		// Practice) and its highlighted answer. Nothing happens until Yes is confirmed.
		pbd::practice::confirm_kind confirm = pbd::practice::confirm_kind::none;
		u32 confirm_choice = pbd::practice::answer_no;
		// The game's five practice options as Practice first showed them. Practice boots fresh for every session, so these
		// are the values the game starts with; Restore Defaults writes them back.
		std::optional<std::array<u32, pbd::practice::game_option_count>> game_defaults;
		// Pause menu column focus (left rail or right list), and the Dummy Action slot the next opening returns to after
		// leaving the ready-to-record state (umax: open on the rail as usual).
		bool rail_focus = true;
		u32 return_slot = umax;
		u32 dropdown_focus = 0;
		u32 page = 0, row = 0;
		// The first row of the page in view.
		u32 first_row = 0;
		// START held through a pending Restart (or under the restart chord's SELECT) until the menu can take it.
		pbd::practice::controls::menu_start start{};
		u64 generation = 0;
		u64 mouse_revision = 0;
		bool hint_pending = false;
	};
	// Restarts: their position and variant, pending resets and the wall-restart diagnostics.
	struct practice_restart_state
	{
		std::optional<pbd::game_lifecycle::placement_token> placement;

	private:
		// The pose is valid immediately. Only the later successful checkpoint captures the fight display.
		std::optional<pbd::game_lifecycle::scope> moment_scope;
		struct fight_display
		{
			std::array<pbd::practice::combo_tracker, 2> combos{};
			std::array<std::optional<s64>, 2> combo_impacts{};
			std::array<u32, 2> health_previous{};
			bool health_valid = false;
			// Practice's own part of Dummy Action and Counter Hit. The game's part goes back with the checkpoint.
			pbd::practice::guard_option guard = pbd::practice::guard_option::game;
			bool counter_hit_random = false;
		} remembered;

		friend struct practice_state;

	public:
		void request_moment(const pbd::game_lifecycle::scope& scope)
		{
			moment_scope = scope;
		}

		// The menu and the way back to the moment both forget one that belongs to an earlier fight. With no moment there is
		// nothing to read from the game.
		template <class Observe, class Expire>
		bool refresh_moment(bool in_match, Observe observe, Expire expire)
		{
			if (!moment_scope)
				return false;
			if (in_match && *moment_scope == observe())
				return true;
			expire();
			moment_scope.reset();
			return false;
		}

		pbd::game_lifecycle::placement position = pbd::game_lifecycle::placement::centre;
		// Restart Settings' Dummy Direction and Switch Positions, which every restart the player makes applies.
		pbd::game_lifecycle::placement_variant variant{};
		std::optional<pbd::game_lifecycle::practice_reset> reset_request;
		u64 reset_serial = 0;
		practice_wall_survey walls;
		practice_sides_log sides;
		session_clock::time_point reset_deadline{};
		bool modifier_held = false;
		// First boundary at which the pending Restart was refused (umax: not refused yet); bounds its retries.
		u32 reset_retry_from = umax;
	};
	// The game's pause and screen, and the native requests Practice makes.
	struct practice_native_state
	{
		bool paused = true, pause_valid = false;
		// The game's pause flag and its menu word as read at this boundary, and whether the frame before it ran.
		bool flag = true, menu_word = false, ran = false;
		pbd::practice::controls::unread_pause unread;
		practice_native_screen screen = screen_none;
		pbd::practice::stage::load_watch load;
		pbd::practice::native::guard_owner guards;
		std::optional<pbd::practice::native::request> request;
		// Preserve the original and last written actions together across a Practice return.
		practice_route_snapshot route;
	};

	struct practice_steps;
	struct practice_control_steps;

	// Practice: its menus, sides, restarts and the player's input. Its private part belongs to the session and Practice's
	// own steps.
	struct practice_state
	{
		friend class pbd::rollback_session;
		friend struct practice_steps;
		friend struct practice_control_steps;
		friend struct pbd::test::local_fight_fixture;

		pbd::practice::start::state opening;
		pbd::practice::dummy_move::session_bank move_bank;
		practice_sides sides;
		std::array<pbd::costume_select::row, 2> costume_rows;
		pbd::custom_files::practice costume_files;
		// This session is Practice (PBD_PRACTICE_REWIND=1). It goes back to the remembered moment through the checkpoint and the
		// journal of a replay's takeover.
		bool enabled = false;
		// SELECT+Circle as the take's stop chord, in either order.
		pbd::practice::controls::record_stop record_stop{};
		// The frame before this boundary really ran (set by the Practice controls); counts those frames for the capture.
		bool frame_advanced = false;
		u64 input_frame = 0;
		practice_input_capture inputs;
		pbd::practice::controls::button_map button_map = pbd::practice::controls::defaults;
		pbd::game_overlay::glyph_family glyphs = pbd::game_overlay::glyph_family::playstation;

	private:
		// Only local Practice with a named store owns a writer. Each boundary borrows it for that call.
		std::unique_ptr<practice_store::memory> store;
		practice_view view;

	public:
		const pbd::practice::snapshot& presentation() const noexcept
		{
			return view;
		}

		// Remember's outcome: the whole moment was saved, or only the position was.
		void moment_remembered();
		void position_remembered();
		// At the session's end: Practice reads no more input and the overlay shows none of it.
		void end_presentation();

	private:
		// The last controller takeover notice shown as a Practice toast.
		u64 controller_notice = 0;
		// Input Delay Frames: the delay chosen, and the player's words waiting in it.
		u32 input_delay_frames = 0;
		pbd::practice::input_delay input_delay{};
		// The last select-scene fields, a line without its type and boundary: a line is written only when they change.
		std::string selection_state_record;
		std::deque<pbd::practice::native::request> sounds;
		// The game's frame counter as the last boundary left it (left_boundary).
		bool boundary_counter_valid = false;
		u32 boundary_counter = 0;
		practice_completed_words completed;
		dummy_word_choice chosen;
		practice_findings found;

	public:
		void left_boundary(const practice_pause_observation& pause) noexcept
		{
			boundary_counter_valid = pause.valid;
			boundary_counter = pause.counter;
		}

		void completed_input(u32 index, bool in_match, const std::array<u16, 2>& words)
		{
			if (!in_match || native.screen != screen_none)
				input_delay.clear();
			completed = {in_match && native.pause_valid, index, words, {sides.of(0), sides.of(1)}};
		}

		void complete_restore_bridge()
		{
			found.history.reset();
			found.health_valid = false;
			view.fighters = {};
			view.fight_live = false;
		}

		// The Action Interval: its place in practice_store::action_intervals.
		u32 interval = practice_store::default_interval;
		// Practice Settings' Training Mode. Offense leaves the dummy to the stock options; Defense shows the recording
		// setup and gives SELECT+Circle to playback in the fight.
		pbd::practice::training_mode training_mode = pbd::practice::training_mode::offense;
		// SELECT has stayed down since the last restart or dummy chord. practice.restart.modifier_held also stays set while
		// another button is held after SELECT lifts; a SELECT pressed again from there is a fresh one (the Exit hold's).
		bool chord_select_held = false;
		// SELECT as a modifier: the player's injected word (port 0) and the recording word (the live controller drives P2).
		pbd::practice::controls::select_modifier select_modifier{}, record_select{};
		pbd::practice::controls::chord_window chord_window{};

	private:
		practice_menu_state menu;

	public:
		bool menu_claimed() const noexcept
		{
			return menu.open || dummy.state == dummy_state::confirm;
		}

		// Each training mode's rows for the dummy, as the store keeps them for its character.
		practice_store::offense_rows offense;
		practice_store::defense_rows defense;
		// SELECT+Circle turned Offense's movement or reaction off.
		bool offense_off = false;
		// The dummy's get-ups, guard, counter hits and throw escapes under way.
		struct reactions_state
		{
			pbd::practice::wakeup_controller wakeup_control, recording_wakeup;
			bool wakeup_suspended = false;
			// Guard All's guard choice (Dummy Action's Guard After First Hit and Random Guard) and Counter Hit's Random, with the
			// host random state their draws come from (pbd::practice::guard_state, guard_frame).
			pbd::practice::guard_state guard;
			pbd::practice::counter_hit_draw counter_hit;
			void option_accepted(const pbd::practice::native::request& command)
			{
				using pbd::practice::native::option;
				if (command.choice == option::counter)
					counter_hit.choose(command.menu_choice == 2);
				else if (command.choice == option::action)
					guard.choose(pbd::practice::dummy_action_choices[command.menu_choice].guard);
			}
			// The game's options are at their defaults again, and so are the choices drawn over them.
			void options_restored()
			{
				guard.choose(pbd::practice::guard_option::game);
				counter_hit.choose(false);
			}
			u32 guard_rng = 0x9e3779b9u;
			// The throw the dummy is breaking now.
			pbd::practice::throw_escape_control throw_escape_control;

			// Ends the get-ups under way, the dummy's and P1's while it records; the chosen options stay.
			void stop_wakeup() noexcept
			{
				wakeup_control.reset();
				recording_wakeup.reset();
				wakeup_suspended = false;
			}
			void stop() noexcept
			{
				stop_wakeup();
				throw_escape_control.reset();
			}
		} reactions;
		// The dummy's movement and what it learns of the fighters' stances.
		struct movement_state
		{
			// The chosen movement's inputs (none for Neutral), rebuilt when the choice changes.
			pbd::practice::movement::input_sequence input_sequence{};
			// Playback's pause while the dummy is hit, knocked down or getting up, with the dummy handed to the stock Dummy
			// Action meanwhile.
			pbd::practice::movement::movement_pause pause{};
			std::array<std::optional<practice_move_sample>, 2> moves{};
			std::array<std::optional<std::pair<u32, u32>>, 2> moves_logged{};
			pbd::practice::movement::rest_learner rest{};
		} movement;
		// Contacts between the fighters and the reactions counted from them.
		struct contact_state
		{
			// Offense with an Action After a Hit or Block: the contact watch while the game's Dummy Action drives the dummy,
			// whether it is running, the counted contacts so far, and a due reaction the next Practice boundary starts.
			pbd::practice::movement::contact_tracker tracker{};
			pbd::practice::reaction_counter reaction_count{};
			bool watching = false, ready = false;

			// The next boundary starts the watch and its count again. The tracker is set up there.
			void reset() noexcept
			{
				reaction_count.reset();
				watching = false;
				ready = false;
			}
		} contact;

	private:
		practice_restart_state restart;

	public:
		void change_arena();
		bool reset_pending() const noexcept
		{
			return restart.reset_request.has_value();
		}

		void restore_moment_display()
		{
			found.combos = restart.remembered.combos;
			found.combo_impacts = restart.remembered.combo_impacts;
			found.health_previous = restart.remembered.health_previous;
			found.health_valid = restart.remembered.health_valid;
			reactions.guard.choose(restart.remembered.guard);
			reactions.counter_hit.choose(restart.remembered.counter_hit_random);
		}

		// The game's pause as Practice asks for it and resumes from it.
		struct pause_state
		{
			bool requested = false, injected = false;
			// The boundary the pause press was injected at, umax once the game showed the pause.
			u32 injected_at = umax;
			bool resume_native = false, resume_injected = false;
			// The resume START sent and not yet answered. While it is in flight the game's pause is
			// on its way out: opening the menu or sending another START then would act on a game that is about to unpause.
			pbd::practice::controls::resume_watch resume_watch{};
			pbd::practice::controls::pause_takeover takeover{};

			bool resume_settling(bool paused) const noexcept
			{
				return paused && resume_watch.in_flight();
			}
		} pause;

	private:
		practice_native_state native;

	public:
		// The game's pause and screen as this boundary's steps read them.
		const practice_native_state& observed_game() const noexcept
		{
			return native;
		}
		void capture_moment(practice_route_snapshot& saved) noexcept
		{
			saved = native.route;
			restart.remembered = {found.combos, found.combo_impacts, found.health_previous, found.health_valid, reactions.guard.option,
				reactions.counter_hit.random};
		}
		void restore_route_for_bridge(practice_route_snapshot saved) noexcept
		{
			native.route = saved;
			reactions.stop();
			invalidate_input();
		}
		void invalidate_input() noexcept
		{
			completed.pending = false;
			chosen.clear();
			boundary_counter_valid = false;
		}

		practice_dummy dummy;

		void restart_contact();
		void clear_rewind_observations();
		void begin_rewind();
		void finish_rewind();
		void begin_placement();

		struct route_request
		{
			bool driven = false, getup = false;
		};
		route_request dummy_route() const;

		// The device and generated words are already known. Sample the host only at P1's modifier check.
		struct port_read
		{
			u32 port, index;
			bool in_match, ignore_takeover;
			u32 device;
			u16 generated;
			u16 (*read_host)() noexcept;
		};
		struct port_result
		{
			u32 word;
			bool start;
		};
		port_result filter_port(const port_read& input, pbd::throw_break::port_record& before_delay);
		// A port's word while the game's pause cannot be read yet.
		u16 select_word(u16 raw, bool ignore_takeover) const noexcept;
		bool press_start(u32 index);

		// Move playback takes the guest route but supplies its own words later.
		bool uses_generated_word(u32 port) const noexcept
		{
			if (!native.pause_valid || !dummy.enabled)
				return false;
			if (port == 0)
				return dummy.state == dummy_state::recording || dummy.state == dummy_state::ready;
			return port == 1 && (dummy.state == dummy_state::recording || dummy.state == dummy_state::playing ||
									dummy.state == dummy_state::ready || (reactions.wakeup_control.armed && reactions.wakeup_control.engaged) ||
									reactions.throw_escape_control.owns());
		}

		bool resume_settling() const noexcept
		{
			return pause.resume_settling(native.paused);
		}

		// The raw flag can suppress paint a boundary before the confirmed pause claims controller input.
		pbd::practice::controls::pause_scene pause_scene(bool in_match) const noexcept
		{
			return {in_match && native.screen == screen_none && native.pause_valid, native.flag,
				native.paused, native.menu_word, menu_claimed(),
				pause.requested, pause.resume_native || pause.resume_watch.in_flight()};
		}
	};
} // namespace pbd::session_runtime
