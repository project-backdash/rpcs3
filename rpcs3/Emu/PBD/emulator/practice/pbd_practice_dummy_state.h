#pragma once

// The dummy of Practice: its recordings, the take in progress and where its playback stands.

#include "Emu/PBD/core/practice/pbd_movement_observation.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_state.h"
#include "Emu/PBD/core/practice/pbd_practice_menu.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/session/pbd_json_words.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"

namespace pbd::session_runtime
{
	using pbd::practice::dummy_state;

	// One of the dummy's eight recordings, as the input words the game read. They are kept in the emulator, only offline, and
	// the dice that pick a slot are the emulator's own, never the game's random numbers.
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
		std::string name;
		u32 frequency = 1; // 0..10, used as the host scheduler's weight
		// The move chosen from the move list, played instead of the recording (which is kept) while set. A slot from an
		// older save can hold several moves and plays one of them at random.
		std::vector<u32> moves;
		std::vector<u16> move_sequence;

		// What the slot plays: its next move, or its recording.
		std::span<const u16> play_words() const;
		// A slot can be scheduled as an action only with at least one input left to play.
		bool playable() const;
	};
	// One round of the dummy's playback, in this order: it plays an action, waits until it can act again, spends the Action
	// Interval with the movement, and waits once more until it stands ready for the next action. The log has the numbers.
	enum class cycle_phase : u32
	{
		action,
		recovery,
		gap,
		ready
	};

	// So many misreadings of the dummy in a row set the reading aside.
	inline constexpr u32 settle_distrust_caps = 3;
	// Where the dummy's playback stands: everything that choosing its word for a frame can change.
	struct dummy_play_position
	{
		bool have_play_slot = false;
		// The word the action gives next, and the frames of the Action Interval still to come.
		u32 play_slot = 0, play_pos = 0, wait = 0;
		u32 rng = 0x6d2b79f5u, cycles = 0;
		cycle_phase phase = cycle_phase::ready;
		// Frames spent waiting for the dummy in this phase, frames the gap ran past its interval to finish a loop pass, and
		// the consecutive neutral frames the dummy has had.
		u32 waited = 0, gap_over = 0, neutral_run = 0;
		// A movement that handed over to the action: the plan, the lead-in already given and the take's start
		// position.
		pbd::practice::movement::flow_plan flow{};
		u32 flow_given = 0, play_first = 0;
		// The dummy was seen out of its resting stance since the action started.
		bool moved = false;
		// Consecutive recoveries that contradicted the rest reading; at settle_distrust_caps the reading is set aside for
		// this character and fixed waits apply.
		u32 caps = 0;
		// Consecutive waits the facing alone held to their cap; at settle_distrust_caps the facing is set aside, unless one
		// has already ended facing P1.
		u32 facing_caps = 0;
		bool facing_proven = false;
		// The gap's movement: its place in the loop, whether it has given a frame since the gap began (its first pass also
		// needs the dummy at rest), and the frames held at the current pass start while the dummy was not ready.
		u32 movement_pos = 0;
		bool movement_started = false;
		u32 pass_waited = 0;
		// A backturned dummy being turned around, before an action or at the start of a movement pass.
		pbd::practice::movement::turn_around turn{};
	};
	// Written by dummy_word alone, before the frame that its word is for. The frame observation takes it when the game's
	// counter shows whether that frame ran; a restart, a restore or the end of the playback clears it.
	struct dummy_word_choice
	{
		// The word a take keeps, and the side it is read with, so that the take keeps it as a relative word.
		bool recorded = false;
		u16 word = 0;
		pbd::practice::movement::screen_side side = pbd::practice::movement::screen_side::right;
		// The position before the word was chosen; the frame observation puts it back when the word's frame did not run.
		std::optional<dummy_play_position> play_before;

		void clear() noexcept
		{
			recorded = false;
			play_before.reset();
		}
	};
	// The dummy's recordings and playback.
	struct practice_dummy : dummy_play_position
	{
		bool diagnostic_write_failed = false;
		bool enabled = false;
		std::array<practice_dummy_slot, pbd::practice::slot_count> slots{};
		dummy_state state = dummy_state::idle;
		u32 slot_index = 0, choice = 0;
		u32 recordings = 0, plays = 0;
		u16 pad = 0, pad_prev = 0;
		bool ignore_until_release = false, mask_ui = false, audio_muted = false;
		// Playback of the movement once, after a contact: its gap ends with its interval instead of looping on. With
		// reaction it is the chosen Dummy Action instead, played once and ended when the dummy has recovered.
		bool once = false, reaction = false;
		// The dummy's health dropped on the frame that just ran.
		bool hit = false;
		// Frames since the dummy's health last dropped, and whether it has been read back at rest since.
		u32 since_hit = pbd::practice::movement::settle_cap_frames;
		bool recovering = false;
		// The Dummy Action the frame whose word was chosen last runs under (route_dummy), umax while unknown: below
		// Controller the game drove the dummy, with it the word at its port did.
		u32 driver = umax;
		// A hit landed in the current gap with no rest reading to restart its movement from.
		bool gap_hit = false;
		// Whether the dummy is at rest at this boundary; empty when there is no usable reading (nothing learned yet, or the
		// reading set aside). Once the reading is in use, a sample that cannot be read counts as away from rest.
		std::optional<bool> rest;

		pbd::diagnostic_output file;
		// Whether the dummy faces P1 at this boundary, from its yaw and both positions; the 16-bit facing
		// decides only without the yaw.
		struct facing_state
		{
			pbd::practice::movement::facing verdict = pbd::practice::movement::facing::unknown;
			std::optional<float> error, error16;
		} facing;
		// A take being recorded.
		struct pending_state
		{
			std::vector<u16> words;
			u32 leading = 0, trailing = 0, chord = 0;
			// The dummy's side on the take's first recorded word (the slot keeps it for the logs).
			std::optional<pbd::practice::movement::screen_side> side;
		} pending;

		// The slots with something to play, recorded or chosen.
		u32 saved() const;
		// The take in progress belongs to the slot that chose Record: its name, its number in the log (from 1) and its row in
		// Practice Settings (in Defense).
		practice_dummy_slot& record_slot();
		std::string record_name() const;
		u32 log_slot() const;
		u32 record_row() const;
		// The take without the stop chord's tail, its neutral ends measured, and the take emptied.
		std::span<const u16> pending_body() const;
		void measure_pending();
		void clear_pending();
		// The playback in progress is Offense's Dummy Action reaction: that one slot, played once.
		bool reacting() const;
		u32 random();
		// The dummy's facing toward P1, read at this boundary, and the fields the dummy's rows share about it.
		void read_facing(bool paired);
		pbd::json::object_writer facing_fields() const;
		void log(std::string_view text);
		// Leaves nothing of what was playing, and starts the parts of a routine again.
		void end_playback(dummy_state next);
		void restart_movement();
		void restart_gap();
		void restart_action(const pbd::practice::movement::flow_plan& plan = {});
		// Reads a slot's next move from the loaded move list; all of them again once another list is loaded.
		// What this slot plays was changed: an action of it that is under way starts again, as its frames are numbered anew.
		void slot_changed(u32 slot_index);
		void pick_slot_move(u32 slot_index, pbd::practice::dummy_move::session_bank& move_bank);
		void slot_moves_refresh(pbd::practice::dummy_move::session_bank& move_bank, u32& loaded_epoch);
		// Playback and the take of the slot that chose Record.
		void stop_playback(u32 index, const char* reason, dummy_word_choice& chosen);
		void arm(u32 index, dummy_word_choice& chosen);
		void start_record(u32 index);
		void stop_record(u32 index, const char* reason, u32 chord_tail = 0);
		void stop_full_take(u32 index);
		void accept(const std::filesystem::path& directory, u32 index);
		void save_input_sequence(const std::filesystem::path& directory, const practice_dummy_slot& slot, u32 index);
	};

	// A slot as the menu names it.
	std::string dummy_slot_name(u32 slot);
	// The start of a row for the dummy's log: what happened, and at which boundary.
	pbd::json::object_writer practice_row(const char* type, u32 boundary);
} // namespace pbd::session_runtime
