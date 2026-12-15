#pragma once

// Practice's state: its menus, the dummy and its options.

#include "Emu/PBD/emulator/rollback/pbd_rollback_session_common.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"
#include "Emu/PBD/emulator/practice/pbd_practice_memory.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_state.h"
#include "Emu/PBD/core/practice/pbd_practice_guard.h"
#include "Emu/PBD/core/practice/pbd_practice_input_delay.h"
#include "Emu/PBD/core/practice/pbd_practice_move_list.h"
#include "Emu/PBD/core/practice/pbd_practice_punish.h"
#include "Emu/PBD/emulator/customs/pbd_costume_select.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"

namespace pbd::session_runtime
{
	// Practice dummy recording is host-owned and offline-only: eight bounded slots of the game's canonical input word;
	// scheduler entropy never touches the guest's RNG.
	struct practice_dummy_slot
	{
		// Opponent-relative words, converted with the side the game reads each frame with.
		std::vector<u16> frames;
		// The dummy's input side on the take's first word, for the logs only (the words are already relative).
		std::optional<pbd::practice::movement::screen_side> side;
		// Trim Neutral skips these at playback; the take itself is kept whole.
		u32 leading_neutral_frames = 0, trailing_neutral_frames = 0;
		// The stop chord's tail: the last frames, which playback always leaves out.
		u32 stop_chord_frames = 0;
		bool trim_neutral = true;
		bool enabled = true;
		std::string name;
		u32 frequency = 1; // 0..10, used as the host scheduler's weight
		u32 interval = 1;  // 0 short, 1 normal, 2 slow, 3 host-side shuffle
		// The move chosen from the move list, played instead of the recording (which is kept) while set. A slot from an
		// older save can hold several moves and plays one of them at random.
		std::vector<u32> moves;
		std::vector<u16> move_sequence;
	};
	// Playback phases: action, recovery gate, gap, ready gate. Only the gap plays the movement loop, and a hit pauses
	// playback until the dummy can act.
	enum practice_dummy_phase_kind : u32
	{
		dummy_action = 0,
		dummy_recover = 1,
		dummy_gap = 2,
		dummy_ready = 3
	};
	// The fighters' move entries (other only for the capture file), read once per Practice boundary next to the screen
	// sides; empty when unreadable. The dummy's resting stances are learned from them.
	struct practice_move_sample
	{
		u32 entry = 0, other = 0;
		u64 identity = 0;
	};
	// practice-inputs.jsonl capture. Diagnostic only; the mutex covers finish(), which may flush from another thread.
	struct practice_input_capture
	{
		std::mutex mutex;
		pbd::diagnostic_output file;
		bool opened = false;
		std::string buffer;
		u64 bytes = 0, rows = 0;
		std::atomic<bool> stopped{false};
		std::chrono::steady_clock::time_point flushed{};
		std::array<std::optional<u16>, 2> last{};

		bool open(const std::filesystem::path& path) noexcept
		{
			try
			{
				const auto utf8 = path.u8string();
				opened = file.open(std::string(utf8.begin(), utf8.end()), fs::rewrite);
				return opened;
			}
			catch (...)
			{
				return false;
			}
		}
		// Rows are worth building only while this holds.
		bool active() const noexcept
		{
			return opened && !stopped.load(std::memory_order_relaxed);
		}

		void flush_locked() noexcept
		{
			if (buffer.empty() || !file || stopped)
			{
				buffer.clear();
				return;
			}
			if (file.write(buffer.data(), buffer.size()) != buffer.size())
				stopped = true;
			bytes += buffer.size();
			buffer.clear();
			flushed = std::chrono::steady_clock::now();
		}
		void append(const std::string& text) noexcept
		{
			try
			{
				std::lock_guard lock(mutex);
				if (stopped || !file)
					return;
				buffer += text;
				++rows;
				if (buffer.size() >= (16u << 10) || std::chrono::steady_clock::now() - flushed >= std::chrono::seconds(1))
					flush_locked();
			}
			catch (...)
			{
				stopped = true;
			}
		}
		void flush() noexcept
		{
			try
			{
				std::lock_guard lock(mutex);
				flush_locked();
			}
			catch (...)
			{
			}
		}
	};
	struct practice_play_checkpoint
	{
		bool valid = false, preview = false, have_slot = false;
		u32 slot = 0, position = 0, wait = 0, rng = 0, cycles = 0, movement = 0;
		u32 phase = 0, gate = 0, gap_over = 0, neutral_run = 0, caps = 0, facing_caps = 0, move_gate = 0;
		bool moved = false, movement_started = false, facing_proven = false;
		u32 turn = 0, flow_given = 0, play_first = 0;
		pbd::practice::movement::flow_plan flow{};
	};
	struct boundary;
	struct tick_dispatch;
	struct practice_steps;
	struct practice_control_steps;
	struct dummy_word_steps;
	struct dummy_cycle_steps;
	struct lesson_steps;
	struct practice_choice_steps;

	// Practice: its menus, sides, restarts and the player's input. Its private part belongs to the session and Practice's
	// own steps.
	struct practice_state
	{
		friend class pbd::rollback_session;
		friend struct boundary;
		friend struct tick_dispatch;
		friend struct practice_steps;
		friend struct practice_control_steps;
		friend struct dummy_word_steps;
		friend struct dummy_cycle_steps;
		friend struct lesson_steps;
		friend struct practice_choice_steps;
		friend struct pbd::test::practice_moment_fixture;

		pbd::practice::start::state opening;
		pbd::practice::lesson::channel lessons;
		pbd::practice::dummy_move::session_bank move_bank;
		std::optional<pbd::practice::movement::screen_side> side_of(u32 fighter) const;
		std::array<pbd::costume_select::row, 2> costume_rows;
		pbd::custom_files::practice costume_files;
		// Practice rewind uses replay takeover's checkpoint, journal and bridge; R3 sets the anchor and SELECT+CROSS
		// returns to it.
		bool rewind = false, rewind_quiet = false;
		// SELECT+Circle as the take's stop chord, in either order.
		pbd::practice::controls::record_stop record_stop{};
		u16 host_pad_prev = 0;
		// The frame before this boundary really ran (set by the Practice controls); counts those frames for the capture.
		bool frame_advanced = false;
		u64 input_frame = 0;
		practice_input_capture inputs;
		pbd::practice::controls::button_map button_map = pbd::practice::controls::defaults;
		pbd::game_overlay::glyph_family glyphs = pbd::game_overlay::glyph_family::playstation;
	private:
		// Only local Practice with a named store owns a writer. Each boundary borrows it for that call.
		std::unique_ptr<practice_store::memory> store;
		pbd::practice::snapshot view{};
		// The notice in view.toast stays until this moment.
		session_clock::time_point notice_until{};

	public:
		const pbd::practice::snapshot& presentation() const noexcept
		{
			return view;
		}

		// Every Practice notice goes through these: a new one replaces the one showing, and publish clears it once its
		// time is up.
		void show_notice(std::string text, session_clock::duration shown_for)
		{
			view.toast = std::move(text);
			notice_until = session_clock::now() + shown_for;
		}
		void show_notice_until(std::string text, session_clock::time_point until)
		{
			view.toast = std::move(text);
			notice_until = until;
		}
		void expire_notice(session_clock::time_point now)
		{
			if (now > notice_until)
				view.toast.clear();
		}
		// Remember's outcome: the whole moment was saved, or only the position was.
		void moment_remembered();
		void position_remembered();
		// At the session's end: Practice reads no more input and the overlay shows none of it.
		void end_presentation();

	private:
		// The last controller takeover notice shown as a Practice toast.
		u64 controller_notice = 0;
		pbd::practice::history_tracker history{};
		// Input Delay Frames: the delay chosen, and the player's words waiting in it.
		u32 input_delay_frames = 0;
		pbd::practice::input_delay input_delay{};
		// Each attacker's latest combo for Attack Info (P1's attacks, then P2's).
		std::array<pbd::practice::combo_tracker, 2> combos{};
		// P1's wavedashes and backdash cancels, for the movement streak pop-up.
		pbd::practice::streak::tracker streak{};
		pbd::practice::precision::tracker precision{};
		// The gap after a blocked attack of the dummy's, for the punish pop-up.
		pbd::practice::punish::watch punish{};
		// The last select-scene probe line, without its boundary: a line is written only when the game's select state changes.
		std::string selection_state_record;

		// A new session can see the same revisions on the same PPU thread.
		// Suppress duplicates only within this session's frame log.
		std::array<std::array<u32, 2>, 2> reported_revisions{};

		bool changed_frame_data(u32 side, u32 reading, u32 calculated) noexcept
		{
			const std::array revisions{reading, calculated};
			if (reported_revisions[side] == revisions)
				return false;
			reported_revisions[side] = revisions;
			return true;
		}

		std::deque<pbd::practice::native::request> sounds;
		bool boundary_counter_valid = false, record_word_valid = false;
		u32 boundary_counter = 0;
		u16 record_word = 0;
		bool history_pending = false;
		u32 history_index = 0;
		std::array<u16, 2> history_words{};
		std::array<std::optional<pbd::practice::movement::screen_side>, 2> history_sides{};
		// Both fighters' camera-projected screen sides, read once per Practice boundary on the owner thread before that
		// boundary's input conversion. Empty when the read was refused (loading, a tie, no match, unverified code).
		std::optional<pbd::fighter_side::screen_sides> sides;
		// The sides the game converts both fighters' directions with on the next frame, read at the
		// same moment. Preferred over the projection, which is refused on most boundaries.
		std::optional<pbd::fighter_side::input_sides> input_sides;
		// Each fighter's last side that was read, for a boundary where neither reading answers.
		std::array<std::optional<pbd::practice::movement::screen_side>, 2> last_sides{};
		// The side the word in practice.record_word is read with, stored with it so the take keeps it as a relative word.
		pbd::practice::movement::screen_side record_side = pbd::practice::movement::screen_side::right;
		practice_play_checkpoint play_before{};
		std::array<u32, 2> health_previous{};
		bool health_valid = false;
	public:
		void completed_input(u32 index, bool in_match, const std::array<u16, 2>& words)
		{
			history_pending = in_match && native.pause_valid;
			history_index = index;
			history_words = words;
			history_sides = {side_of(0), side_of(1)};
		}

		void complete_restore_bridge()
		{
			history.reset();
			health_valid = false;
			view.fighters = {};
			view.fight_live = false;
		}

		u32 play_mode = 2, interval = 3;
		// Practice Settings' Training Mode. Offense leaves the dummy to the stock options; Defense shows the recording
		// setup and gives SELECT+Circle to playback in the fight.
		pbd::practice::training_mode training_mode = pbd::practice::training_mode::offense;
		// SELECT has stayed down since the last restart or dummy chord. practice.restart.modifier_held also stays set while
		// another button is held after SELECT lifts; a SELECT pressed again from there is a fresh one (the Exit hold's).
		bool chord_select_held = false;
		// SELECT as a modifier: the player's injected word (port 0) and the recording word (the live controller drives P2).
		pbd::practice::controls::select_modifier select_modifier{}, record_select{};
		pbd::practice::controls::chord_window chord_window{};
		u32 input_leaks = 0;
		session_clock::time_point health_next{};
	private:
		// The pause menu: its focus, dropdowns, questions and move list.
		struct menu_state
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
			// Playback picks among the filled slots weighted by each slot's frequency (the menu's L1/R1 picker).
			u32 page = 0, row = 0;
			// START held through a pending Restart (or under the restart chord's SELECT) until the menu can take it.
			pbd::practice::controls::menu_start start{};
			u64 generation = 0;
			u64 mouse_revision = 0;
			bool hint_pending = false;
		} menu;

	public:
		bool menu_claimed() const noexcept
		{
			return menu.open || dummy.state == dummy_state::confirm;
		}

		// Offense: the dummy's movement and its reaction after a hit or block.
		struct offense_state
		{
			// Offense's own dummy rows: Movement with its Wavedash Speed, and the reaction after a hit or block.
			pbd::practice::movement::preset movement = pbd::practice::movement::preset::none;
			u32 wavedash_speed = pbd::practice::movement::default_wavedash_speed;
			pbd::practice::after_contact after = pbd::practice::after_contact::none;
			// The reaction's slot or movement input, and the Count and After rows.
			u32 reaction_slot = 0;
			pbd::practice::movement::reaction_input reaction_input = pbd::practice::movement::reaction_input::backdash;
			pbd::practice::contact_counted counted = pbd::practice::contact_counted::either;
			u32 times = pbd::practice::min_reaction_times;
			bool movement_off = false;
		} offense;
		// The dummy's wake-up, guard, counter-hit and throw-escape options.
		struct reactions_state
		{
			pbd::practice::wakeup_option wakeup = pbd::practice::wakeup_option::stand_up;
			pbd::practice::wakeup_controller wakeup_control, recording_wakeup;
			bool wakeup_suspended = false;
			// Guard All's guard choice (Dummy Action's Guard After First Hit and Random Guard) and Counter Hit's Random, with the
			// host random state their draws come from (pbd::practice::guard_state, practice_guard_frame).
			pbd::practice::guard_state guard;
			pbd::practice::counter_hit_draw counter_hit;
			u32 guard_rng = 0x9e3779b9u;
			// Throw Escape: whether the dummy breaks the player's throws, and the throw it is breaking now.
			pbd::practice::throw_escape_option throw_escape = pbd::practice::throw_escape_option::none;
			pbd::practice::throw_escape_control throw_escape_control;
		} reactions;
		// The dummy's movement preset and what it learns of the fighters' stances.
		struct movement_state
		{
			// Movement Between Actions: the loop chosen for the dummy (Neutral has none), its sequence (rebuilt when the choice
			// changes) and the loop cursor.
			pbd::practice::movement::preset preset = pbd::practice::movement::preset::none;
			pbd::practice::movement::input_sequence input_sequence{};
			u32 pos = 0;
			// Defense's Wavedash Speed (crouch dashes a second) and Wavedash End: how a wavedash flows into each action.
			u32 wavedash_speed = pbd::practice::movement::default_wavedash_speed;
			pbd::practice::movement::wavedash_end wavedash_end = pbd::practice::movement::wavedash_end::crouch_dash;
			// Defense's Dash End: how Continuous Forward Dash and Continuous Backdash flow into each action.
			pbd::practice::movement::dash_end dash_end = pbd::practice::movement::dash_end::into_move;
			// Playback's pause while the dummy is hit, knocked down or getting up, with the dummy handed to the stock Dummy
			// Action meanwhile.
			pbd::practice::movement::movement_pause pause{};
			std::array<std::optional<practice_move_sample>, 2> moves{};
			std::array<std::optional<std::pair<u32, u32>>, 2> moves_logged{};
			pbd::practice::movement::rest_learner rest{};
			bool started = false;
		} movement;
		// Contacts between the fighters and the reactions counted from them.
		struct contact_state
		{
			// Offense with an Action After a Hit or Block: the contact watch while the game's Dummy Action drives the dummy,
			// whether it is running, the counted contacts so far, and a due reaction the next Practice boundary starts.
			pbd::practice::movement::contact_tracker tracker{};
			pbd::practice::reaction_counter reaction_count{};
			bool watching = false, ready = false;
		} contact;
	private:
		// Restarts: their position and variant, pending resets and the wall-restart diagnostics.
		struct restart_state
		{
			std::optional<pbd::game_lifecycle::placement_token> placement;

		private:
			// The pose is valid immediately. Only the later successful checkpoint captures the fight display.
			std::optional<pbd::game_lifecycle::scope> moment_scope;
			struct fight_display
			{
				std::array<pbd::practice::combo_tracker, 2> combos{};
				std::array<u32, 2> health_previous{};
				bool health_valid = false;
			} remembered;

			friend struct practice_state;

		public:
			void request_moment(const pbd::game_lifecycle::scope& scope)
			{
				moment_scope = scope;
			}

			// The menu and Recall both retire stale anchors. Avoid a guest read when no moment exists.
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
			// Wall-restart diagnostic: the Practice scope (one per stage load) last surveyed, whether its line was written, and
			// the attempts so far while its collection could not be read yet.
			pbd::game_lifecycle::scope wall_scope{};
			bool wall_reported = false;
			u32 wall_attempts = 0, wall_wait = 0;
			// practice_reset_sides diagnostic state for the wall restart being followed.
			u64 sides_request = 0;
			u32 sides_target = 0, sides_logged = 0;
			bool sides_armed = false, sides_provisional = false;
			session_clock::time_point reset_deadline{};
			bool modifier_held = false;
			// First boundary at which the pending Restart was refused (umax: not refused yet); bounds its retries.
			u32 reset_retry_from = umax;
		} restart;

	public:
		void change_arena();
		bool reset_pending() const noexcept
		{
			return restart.reset_request.has_value();
		}

		void restore_moment_display()
		{
			combos = restart.remembered.combos;
			health_previous = restart.remembered.health_previous;
			health_valid = restart.remembered.health_valid;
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
		} pause;
#ifdef PBD_DIAGNOSTIC_BUILD
		// A scripted Remember and Restart, as offsets from the first Practice battle boundary (PBD_PRACTICE_REWIND_TEST).
		struct test_state
		{
			u32 remember = umax, restart = umax;
			bool remembered = false, restarted = false;
		} test;
#endif
		// The game's pause and the native requests Practice makes.
	private:
		struct native_state
		{
			bool paused = true, pause_valid = false;
			// The game's pause flag and its menu word as read at this boundary, and whether the frame before it ran
			//.
			bool flag = true, menu_word = false, ran = false;
			u32 screen = 0;
			pbd::practice::stage::load_watch load;
			pbd::practice::native::guard_owner guards;
			std::optional<pbd::practice::native::request> request;
			// Preserve the original and last written actions together across a Practice return.
			practice_route_snapshot route;
		} native;

	public:
		void capture_moment(practice_route_snapshot& saved) noexcept
		{
			saved = native.route;
			restart.remembered = {combos, health_previous, health_valid};
		}
		void restore_route_for_bridge(practice_route_snapshot saved) noexcept
		{
			native.route = saved;
			reactions.wakeup_control.reset();
			reactions.recording_wakeup.reset();
			reactions.wakeup_suspended = false;
			reactions.throw_escape_control.reset();
			invalidate_input();
		}
		void invalidate_input() noexcept
		{
			history_pending = false;
			record_word_valid = false;
			play_before.valid = false;
			boundary_counter_valid = false;
		}
		// The dummy: its recordings, playback, movement and gates.
		struct dummy_engine_state
		{
			bool diagnostic_write_failed = false;
			bool enabled = false;
			std::array<practice_dummy_slot, 8> slots{};
			dummy_state state = dummy_state::idle;
			u32 slot_index = 0, choice = 0, menu_row = 0;
			u32 play_slot = 0, play_pos = 0, wait = 0;
			u32 rng = 0x6d2b79f5u, recordings = 0, plays = 0, cycles = 0;
			u16 pad = 0, pad_prev = 0;
			bool ignore_until_release = false, mask_ui = false, audio_muted = false;
			bool have_play_slot = false;
			// Playback of the movement once, after a contact: its gap ends with its interval instead of looping on. With
			// practice.dummy.reaction it is the chosen Dummy Action instead, played once and ended when the dummy has recovered.
			bool once = false, reaction = false;
			// The dummy's health dropped on the frame that just ran.
			bool hit = false;
			// Frames since the dummy's health last dropped, and whether it has been read back at rest since.
			u32 since_hit = pbd::practice::movement::settle_cap_frames;
			bool recovering = false;
			// The Dummy Action the frame whose word was chosen last runs under (practice_dummy_route): below 10 one of the game's
			// own, 10 Controller (the port word drives it), umax unknown. The next boundary reads it as who drove that frame.
			u32 driver = umax;
			// A hit landed in the current gap with no rest reading to restart its movement from.
			bool gap_hit = false;
			u32 phase = dummy_ready;
			// Frames given in the current gate, frames the gap ran past its interval to finish a loop pass, and the consecutive
			// neutral frames the dummy has had.
			u32 gate = 0, gap_over = 0, neutral_run = 0;
			// A movement that handed over to the action: the plan, the lead-in already given and the take's start
			// position.
			pbd::practice::movement::flow_plan flow{};
			u32 flow_given = 0, play_first = 0;
			// The dummy was seen out of its resting stance since the action started.
			bool moved = false;
			// Consecutive recovery gates the reading contradicted; at settle_distrust_caps the reading is set aside for
			// this character and fixed waits apply.
			u32 caps = 0;
			// Whether the dummy is at rest at this boundary; empty when there is no usable reading (nothing learned yet, or the
			// reading set aside). Once the reading is in use, a sample that cannot be read counts as away from rest.
			std::optional<bool> rest;
			// The gap's movement: frames held at the current pass start while the dummy was not ready, and whether the movement
			// has given a frame since the gap began (its first pass also needs the dummy at rest).
			u32 move_gate = 0;
			// A backturned dummy being turned around at a ready gate or a movement pass start.
			pbd::practice::movement::turn_around turn{};

			pbd::diagnostic_output file;
			bool preview = false;
#ifdef PBD_DIAGNOSTIC_BUILD
			// A scripted recording (PBD_PRACTICE_DUMMY_TEST).
			struct test_state
			{
				u32 start = umax, stop = umax, end = umax;
				u16 word = 0;
				bool started = false, stopped = false, complete = false;
			} test;
#endif
			// Whether the dummy faces P1, and how far that reading is trusted.
			struct facing_state
			{
				// Whether the dummy faces P1 at this boundary, from its yaw and both positions; the 16-bit facing
				// decides only without the yaw.
				pbd::practice::movement::facing verdict = pbd::practice::movement::facing::unknown;
				std::optional<float> error, error16;
				// Consecutive gates the facing alone held to their cap; at settle_distrust_caps the facing is set
				// aside, unless a gate has already ended facing P1.
				u32 caps = 0;
				bool proven = false;
			} facing;
			// A take being recorded.
			struct pending_state
			{
				std::vector<u16> words;
				u32 leading = 0, trailing = 0, chord = 0;
				// The dummy's side on the take's first recorded word (the slot keeps it for the logs).
				std::optional<pbd::practice::movement::screen_side> side;
			} pending;
		} dummy;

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
			const u16& generated;
			u16 (*read_host)() noexcept;
		};
		struct port_result
		{
			u32 word;
			bool start;
		};
		port_result filter_port(const port_read& input, pbd::throw_break::port_record& before_delay);

		// Lesson and move playback take the guest route but supply their own words later.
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
			return native.paused && pause.resume_watch.in_flight();
		}

		// The raw flag can suppress paint a boundary before the confirmed pause claims controller input.
		pbd::practice::controls::pause_scene pause_scene(bool in_match) const noexcept
		{
			return {in_match && native.screen == 0 && native.pause_valid, native.flag,
				native.paused, native.menu_word, menu_claimed(),
				pause.requested, pause.resume_native || pause.resume_watch.in_flight()};
		}
	};
} // namespace pbd::session_runtime
