#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_dummy_journal.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/practice/pbd_practice_takes.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"

namespace
{
	u64 dummy_digest(const std::vector<u16>& frames)
	{
		// Not the usual start value: the logs have always named a recording from this one.
		pbd::fnv1a64 hash(1469598103934665603ull);
		for (const u16 word : frames)
			hash.add_little_endian(word);
		return hash.value();
	}

	bool write_diagnostic_file(const std::filesystem::path& path, std::string_view text) noexcept
	{
		try
		{
			const auto utf8 = pbd::env::to_utf8(path);
			pbd::diagnostic_output out(utf8, fs::rewrite);
			return out && out.write(text.data(), text.size()) == text.size();
		}
		catch (...)
		{
			return false;
		}
	}
} // namespace

namespace movement = pbd::practice::movement;

std::string pbd::session_runtime::dummy_journal::all_at_frequency_zero(u32 index, bool movement_alone)
{
	return practice_row("dummy_all_frequency_zero", index)
	    .boolean("movement_alone", movement_alone)
	    .line();
}

std::string pbd::session_runtime::dummy_journal::play_started(const practice_dummy& dummy, u32 index, pbd::practice::movement::preset movement, pbd::practice::training_mode mode)
{
	return practice_row("dummy_play_start", index)
	    .integer("slot", dummy.have_play_slot ? dummy.play_slot + 1 : 0u)
	    .integer("saved", dummy.saved())
	    .integer("rng", dummy.rng)
	    .integer("opening_gap", dummy.wait)
	    .boolean("rest_reader", dummy.rest.has_value())
	    .integer("movement", static_cast<u32>(movement))
	    .integer("mode", static_cast<u32>(mode))
	    .boolean("once", dummy.once)
	    .line();
}

std::string pbd::session_runtime::dummy_journal::restarted(const practice_dummy& dummy, u32 index, const restart_facts& restart)
{
	const u32 shown_slot = dummy.state == dummy_state::playing && dummy.have_play_slot ? dummy.play_slot : dummy.slot_index;
	return practice_row("dummy_restart", index)
	    .integer("from", index)
	    .integer("to", restart.to)
	    .integer("pass", restart.pass)
	    .integer("state", static_cast<u32>(dummy.state))
	    .integer("slot", shown_slot + 1)
	    .integer("position_before", restart.position_before)
	    .integer("position", dummy.play_pos)
	    .integer("wait", dummy.wait)
	    .boolean("ignore", true)
	    .integer("pending_frames", static_cast<u32>(dummy.pending.words.size()))
	    .line();
}

std::string pbd::session_runtime::dummy_journal::routine_ended(u32 index, const char* reason, u32 slot)
{
	return practice_row("dummy_play_stop", index)
	    .string("reason", reason)
	    .integer("slot", slot)
	    .line();
}

std::string pbd::session_runtime::dummy_journal::play_stopped(u32 index, const char* reason)
{
	return practice_row("dummy_play_stop", index)
	    .string("reason", reason)
	    .line();
}

std::string pbd::session_runtime::dummy_journal::record_started(const practice_dummy& dummy, u32 index)
{
	return practice_row("dummy_record_start", index)
	    .integer("slot", dummy.log_slot())
	    .integer("cap_frames", pbd::practice::max_take_words)
	    .line();
}

std::string pbd::session_runtime::dummy_journal::record_armed(const practice_dummy& dummy, u32 index)
{
	return practice_row("dummy_record_ready", index)
	    .integer("slot", dummy.log_slot())
	    .line();
}

std::string pbd::session_runtime::dummy_journal::record_stopped(const practice_dummy& dummy, u32 index, const char* reason)
{
	return practice_row("dummy_record_stop", index)
	    .integer("slot", dummy.log_slot())
	    .string("reason", reason)
	    .integer("frames", static_cast<u32>(dummy.pending.words.size()))
	    .integer("stop_chord_frames", dummy.pending.chord)
	    .hex("digest", dummy_digest(dummy.pending.words))
	    .line();
}

std::string pbd::session_runtime::dummy_journal::record_accepted(const practice_dummy_slot& slot, u32 index, u32 number)
{
	return practice_row("dummy_record_accept", index)
	    .integer("slot", number)
	    .integer("frames", static_cast<u32>(slot.frames.size()))
	    .integer("playback_frames", static_cast<u32>(slot.play_words().size()))
	    .integer("leading_neutral_frames", slot.leading_neutral_frames)
	    .integer("trailing_neutral_frames", slot.trailing_neutral_frames)
	    .integer("stop_chord_frames", slot.stop_chord_frames)
	    .boolean("trim", slot.trim_neutral)
	    .boolean("playable", pbd::practice::controls::has_input(slot.play_words()))
	    .integer("frequency", slot.frequency)
	    .line();
}

std::string pbd::session_runtime::dummy_journal::cycle_started(const practice_dummy& dummy, u32 index, u32 interval, pbd::practice::movement::preset movement)
{
	return practice_row("dummy_cycle", index)
	    .integer("cycle", dummy.cycles)
	    .integer("next_slot", dummy.have_play_slot ? dummy.play_slot + 1 : 0u)
	    .integer("interval_frames", interval)
	    .integer("rng", dummy.rng)
	    .integer("movement", static_cast<u32>(movement))
	    .line();
}

// Writes an accepted take to practice-dummy-slot-<n>.json with opponent-relative words. Diagnostic only.
void pbd::session_runtime::practice_dummy::save_input_sequence(
	const std::filesystem::path& directory, const practice_dummy_slot& slot, u32 index)
{
	if (directory.empty() || diagnostic_write_failed)
		return;
	const u32 log_slot = this->log_slot();
	try
	{
		const auto played = slot.play_words();
		const u32 first = played.empty() ? 0u : static_cast<u32>(played.data() - slot.frames.data());
		std::string words;
		words.reserve(slot.frames.size() * 9);
		for (const u16 word : slot.frames)
		{
			if (!words.empty())
				words += ",";
			words += "\"" + movement::word_hex(word) + "\"";
		}
		const std::string text = pbd::json::object_writer{}
		                             .integer("schema", 2)
		                             .integer("slot", log_slot)
		                             .string("name", record_name())
		                             .integer("boundary", index)
		                             .integer("recording", recordings)
		                             .string("side", movement::side_text(slot.side))
		                             .integer("frames", static_cast<u32>(slot.frames.size()))
		                             .boolean("trim", slot.trim_neutral)
		                             .integer("leading_neutral_frames", slot.leading_neutral_frames)
		                             .integer("trailing_neutral_frames", slot.trailing_neutral_frames)
		                             .integer("stop_chord_frames", slot.stop_chord_frames)
		                             .integer("playback_first", first)
		                             .integer("playback_end", first + static_cast<u32>(played.size()))
		                             .integer("playback_frames", static_cast<u32>(played.size()))
		                             .hex("digest", dummy_digest(slot.frames))
		                             .value("steps", movement::steps_json(slot.frames, movement::screen_side::left))
		                             .value("words", '[' + words + ']')
		                             .line();
		const std::string file = fmt::format("practice-dummy-slot-%u.json", log_slot);
		const bool written = write_diagnostic_file(directory / file, text);
		if (!written)
		{
			diagnostic_write_failed = true;
			pbd_session_log.error("Dummy recording diagnostics disabled: slot %u could not be written.", log_slot);
		}
		log(practice_row("dummy_tape_saved", index)
				.integer("slot", log_slot)
				.string("file", file)
				.boolean("written", written)
				.line());
	}
	catch (...)
	{
		diagnostic_write_failed = true;
		pbd_session_log.error("Dummy recording diagnostics disabled: slot %u publication failed.", log_slot);
	}
}
