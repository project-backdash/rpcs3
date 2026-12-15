#pragma once

// Practice's recording and dummy playback at one boundary, with the Practice store borrowed for it.
namespace pbd::session_runtime
{
	struct practice_steps : boundary
	{
		practice_store::memory* practice_memory;
		explicit practice_steps(boundary call) : boundary(call), practice_memory(call.practice.store.get()) {}
		template <typename... Args>
		void log_error(Args&&... args)
		{
			pbd_session_log.error(std::forward<Args>(args)...);
		}

		// The recording, input and movement observations share the same Practice state.
		u32 practice_dummy_saved();
		std::string practice_record_name();
		u32 practice_record_log_slot();
		u32 practice_record_row();
		void practice_measure_pending();
		void practice_clear_pending();
		bool practice_can_change_situation();
		bool practice_dummy_available();
		bool practice_dummy_all_zero();
		u64 practice_dummy_digest(const std::vector<u16>& frames);
		void practice_dummy_log(std::string text);
		void practice_dummy_publish();
		u32 practice_dummy_random();
		void practice_read_sides();
		void practice_sides_row(u32 index, u32 after, const char* at, const pbd::game_lifecycle::sides_sample& sample,
			bool provisional);
		void practice_sides_follow(u32 index);
		void practice_capture_inputs();
		void practice_capture_mark(const char* kind, u32 index);
		std::string practice_facing_json();
		void practice_read_moves(u32 index);
		void read_dummy_facing(bool paired);
		void learn_dummy_rest(u32 index, const std::optional<practice_move_sample>& dummy);
		void practice_save_input_sequence(const auto& slot, u32 log_slot, const std::string& name, u32 index);
		void practice_movement_refresh();
		void practice_pick_slot_move(u32 slot_index);
		void practice_slot_moves_refresh();
		// Practice menus and saved game options hold input and pause.
		u16 practice_select_word(u16 raw);
		bool practice_memory_pause();
		// Practice's dummy playback, contact reads and native routes.
		bool practice_offense_movement_on();
		bool practice_offense_reacts();
		void practice_watch_contact(u32 index);
		std::optional<u32> release_dummy_route(u32 index, u32 singleton, u32 page, std::array<be_t<u32>, 2>& actions, bool controlled);
		std::optional<u32> apply_dummy_route(u32 index, u32 singleton, std::array<be_t<u32>, 2>& actions, bool driven, bool getup, bool lifted);
		void observe_dummy_playback_contact(u32 index, bool hit);
		bool choose_reaction_slot();
		std::optional<u16> dummy_throw_escape(u32 index);
		std::optional<u16> dummy_wakeup_word(u32 index);
		u16 practice_recording_wakeup();
		u32 practice_dummy_route(u32 index);
		void practice_getup_guard();
		void practice_guard_frame(const std::array<u32, 2>& contacts, bool hit);
		void practice_counter_hit_write(bool on);
		bool practice_dummy_choose_slot();
		void practice_dummy_begin_cycle();
		bool practice_dummy_begin_routine();
		bool practice_dummy_start_playback(u32 index);
		void practice_offense_begin(u32 index);
		void practice_restart_after_restore(u32 from);
		void practice_dummy_stop_playback(u32 index, const char* reason);
		void practice_dummy_start_record(u32 index);
		void practice_dummy_arm(u32 index);
		void practice_dummy_stop_record(u32 index, const char* reason, u32 chord_tail = 0);
		void practice_dummy_accept(u32 index, bool autoplay = true);
		u16 practice_dummy_word(u32 index);
		// The dummy's word when no playback cycle runs: none, the word being recorded, or the preview's.
		std::optional<u16> dummy_word_without_cycle(u32 index);
		void log_practice_select(u32 index);
		auto practice_slot_frames(const auto& slot);
		auto practice_slot_playable(const auto& slot);
		auto& practice_record_slot();
		auto practice_pending_body();
		auto practice_pending_frames();
		auto practice_dummy_side();
		auto practice_active_movement();
		const char* practice_movement_label();
		auto practice_movement_alone();
		auto practice_dummy_reacting();
		bool practice_move_reactions_on();
	};
} // namespace pbd::session_runtime

// A slot with moves from the move list plays its next move; otherwise its recording.
auto pbd::session_runtime::practice_steps::practice_slot_frames(const auto& slot)
{
	if (!slot.moves.empty())
		return std::span<const u16>(slot.move_sequence);
	return pbd::practice::controls::playback_frames(pbd::practice::controls::take_body(slot.frames, slot.stop_chord_frames),
		slot.leading_neutral_frames, slot.trailing_neutral_frames, slot.trim_neutral);
}

// A slot can be scheduled as an action only with at least one input left to play.
auto pbd::session_runtime::practice_steps::practice_slot_playable(const auto& slot)
{
	return slot.enabled && pbd::practice::controls::has_input(practice_slot_frames(slot));
}

// Writes an accepted take to practice-dummy-slot-<n>.json with opponent-relative words. Diagnostic only.
void pbd::session_runtime::practice_steps::practice_save_input_sequence(const auto& slot, u32 log_slot, const std::string& name,
	u32 index)
{
	if (engine.checkpoint.capture_directory.empty() || practice.dummy.diagnostic_write_failed)
		return;
	try
	{
		namespace movement = pbd::practice::movement;
		const auto played = practice_slot_frames(slot);
		const u32 first = played.empty() ? 0u : static_cast<u32>(played.data() - slot.frames.data());
		std::string words;
		words.reserve(slot.frames.size() * 9);
		for (const u16 word : slot.frames)
		{
			if (!words.empty())
				words += ",";
			words += "\"" + movement::word_hex(word) + "\"";
		}
		const auto side = movement::screen_side::left;
		const std::string text = fmt::format("{\"schema\":2,\"slot\":%u,\"name\":\"%s\",\"boundary\":%u,\"recording\":%u,\"side\":\"%s\","
											 "\"frames\":%u,\"trim\":%s,\"leading_neutral_frames\":%u,\"trailing_neutral_frames\":%u,\"stop_chord_frames\":%u,\"playback_first\":%u,\"playback_end\":%u,"
											 "\"playback_frames\":%u,\"digest\":\"%016x\",\"steps\":%s,\"words\":[%s]}\n",
			log_slot, name, index, practice.dummy.recordings, movement::side_text(slot.side), static_cast<u32>(slot.frames.size()),
			json_bool(slot.trim_neutral), slot.leading_neutral_frames, slot.trailing_neutral_frames, slot.stop_chord_frames, first,
			first + static_cast<u32>(played.size()), static_cast<u32>(played.size()), practice_dummy_digest(slot.frames),
			movement::steps_json(slot.frames, side), words);
		const std::string file = fmt::format("practice-dummy-slot-%u.json", log_slot);
		const bool written = write_diagnostic_file(engine.checkpoint.capture_directory / file, text);
		if (!written)
		{
			practice.dummy.diagnostic_write_failed = true;
			log_error("Dummy recording diagnostics disabled: slot %u could not be written.", log_slot);
		}
		practice_dummy_log(fmt::format("{\"type\":\"dummy_tape_saved\",\"boundary\":%u,\"slot\":%u,\"file\":\"%s\",\"written\":%s}\n",
			index, log_slot, file, json_bool(written)));
	}
	catch (...)
	{
		practice.dummy.diagnostic_write_failed = true;
		log_error("Dummy recording diagnostics disabled: slot %u publication failed.", log_slot);
	}
}

// The take in progress belongs to the action slot that chose Record. The dummy log numbers action slots from 1.
inline auto& pbd::session_runtime::practice_steps::practice_record_slot()
{
	return practice.dummy.slots[practice.dummy.slot_index];
}

inline auto pbd::session_runtime::practice_steps::practice_pending_body()
{
	return pbd::practice::controls::take_body(practice.dummy.pending.words, practice.dummy.pending.chord);
}

inline auto pbd::session_runtime::practice_steps::practice_pending_frames()
{
	return pbd::practice::controls::playback_frames(practice_pending_body(), practice.dummy.pending.leading,
		practice.dummy.pending.trailing, practice_record_slot().trim_neutral);
}

// The dummy's side for converting relative words; without a reading the last side stands, and before any the right.
inline auto pbd::session_runtime::practice_steps::practice_dummy_side()
{
	return practice.side_of(1).value_or(practice.last_sides[1].value_or(pbd::practice::movement::screen_side::right));
}

// The movement of the training mode in view: Defense's Movement Between Actions, or Offense's Movement Technique.
inline auto pbd::session_runtime::practice_steps::practice_active_movement()
{
	return practice.training_mode == pbd::practice::training_mode::offense ? practice.offense.movement : practice.movement.preset;
}

// The name of what the movement sequence plays: Offense's reaction input when Action After a Hit or Block is one, otherwise
// the training mode's movement.
inline const char* pbd::session_runtime::practice_steps::practice_movement_label()
{
	if (practice.training_mode == pbd::practice::training_mode::offense && practice.offense.after == pbd::practice::after_contact::movement)
		return pbd::practice::movement::reaction_input_name(practice.offense.reaction_input);
	return pbd::practice::movement::preset_name(practice_active_movement());
}

// Offense's Action After a Hit or Block plays moves from the move list: its own contact watch
// and playback drive the dummy, and the recorded and movement reactions stand aside.
inline bool pbd::session_runtime::practice_steps::practice_move_reactions_on()
{
	return practice.training_mode == pbd::practice::training_mode::offense && practice.move_bank.get().link.reactions.enabled();
}

// Whether the movement plays with no action: a continuous one, or any one played once after a contact.
inline auto pbd::session_runtime::practice_steps::practice_movement_alone()
{
	return !practice.movement.input_sequence.empty() && (practice.dummy.once || pbd::practice::movement::plays_alone(practice.movement.input_sequence));
}

// The playback in progress is Offense's Dummy Action reaction: that one slot, played once.
inline auto pbd::session_runtime::practice_steps::practice_dummy_reacting()
{
	return practice.dummy.once && practice.dummy.reaction;
}
