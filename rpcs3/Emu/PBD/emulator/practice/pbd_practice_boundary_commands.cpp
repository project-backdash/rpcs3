#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"

using namespace pbd::session_runtime;

std::optional<replay_control_result> pbd::session_runtime::practice_control_steps::observe_stage_load()
{
	const auto load = pbd::practice::commands::observe_load(practice.native.load, index);
	if (load == pbd::practice::stage::progress::waiting)
	{
		if (practice.lessons.controls_dummy())
			practice.lessons.finish("not_ready");
		practice.dummy.mask_ui = true;
		pbd::practice::input_claim().store(true, std::memory_order_release);
		trace_pad(pbd_local_pad_word(), 0, 0);
		practice.dummy.pad = practice.dummy.pad_prev = 0;
		pbd::practice::publish({});
		return replay_control_result::go;
	}
	if (load != pbd::practice::stage::progress::none)
		practice.dummy.log(practice_row("practice_stage_load", index)
				.integer("progress", static_cast<u32>(load))
				.line());
	if (load == pbd::practice::stage::progress::invalid || load == pbd::practice::stage::progress::timed_out)
	{
		pbd_session_log.error("Practice stage load did not reach the requested fight.");
		close_practice_game();
		return replay_control_result::stopped;
	}
	if (load == pbd::practice::stage::progress::complete)
	{
		practice.native.screen = screen_none;
		practice.dummy.ignore_until_release = true;
	}
	return std::nullopt;
}

void pbd::session_runtime::practice_dummy::stop_full_take(u32 index)
{
	if (enabled && state == dummy_state::recording && pending.words.size() >= pbd::practice::max_take_words)
		stop_record(index, "cap");
}

// The moves chosen from the game's move list, for Offense's Action After a Hit or Block and for Defense's slots.
void pbd::session_runtime::practice_control_steps::update_dummy_moves()
{
	namespace dummy_move = pbd::practice::dummy_move;
	const auto native = pbd::practice::native::inspect(true);
	auto& moves = practice.move_bank.get();
	practice.move_bank.bind_callbacks();
	const bool dummy_free = practice.dummy.state == dummy_state::idle || practice.dummy.state == dummy_state::playing;
	dummy_move::boundary_state now;
	now.live = practice.dummy.enabled && practice.view.fight_live && !run.online && native.practice;
	// They play only in Offense, and SELECT+Circle turns them off.
	now.react_allowed = dummy_free && !practice.lessons.controls_dummy() &&
	                    practice.training_mode == pbd::practice::training_mode::offense && !practice.offense_off;
	now.paused = practice.native.paused || practice.menu.open || run.overlay.claim ||
	             practice.restart.reset_request.has_value() || !practice.native.pause_valid;
	now.advanced = practice.frame_advanced;
	now.port = native.port ^ 1u;
	now.counter = practice.boundary_counter;
	dummy_move::boundary(moves, ppu, {practice.offense.counted, practice.offense.times}, now, practice_memory ? &practice_memory->files : nullptr,
		[&](u32 slot) -> std::optional<std::vector<u16>>
		{
			if (slot >= practice.dummy.slots.size())
				return {};
			const auto frames = practice.dummy.slots[slot].play_words();
			if (frames.empty())
				return {};
			return std::vector<u16>(frames.begin(), frames.end());
		});
	follow_chosen_moves(moves.link.reactions.enabled());
	if (options().move_reactions_on() && practice.dummy.state == dummy_state::playing)
		practice.dummy.stop_playback(index, "move_reactions", practice.chosen);
	// Slots with moves read their next move from the dummy's list once it is loaded (again).
	practice.dummy.slot_moves_refresh(practice.move_bank, practice.menu.slot_moves_epoch);
	dummy_move::consume_events(moves, [&](const auto& event)
		{
			practice.dummy.log(pbd::json::object_writer{}
					.string("type", "dummy_move")
					.integer("event", static_cast<u32>(event.kind))
					.integer("counter", event.counter)
					.integer("id", event.id)
					.integer("variant", event.variant)
					.integer("value", event.value)
					.line());
		});
}

// Moves set or cleared from the launcher's move picker change Offense's Action After a Hit or Block: the row is Moves
// exactly while moves are set.
void pbd::session_runtime::practice_control_steps::follow_chosen_moves(bool moves_set)
{
	using pbd::practice::after_contact;
	if (moves_set == (practice.offense.reaction.kind == after_contact::moves))
		return;
	practice.offense.reaction.kind = moves_set ? after_contact::moves : after_contact::none;
	practice.offense_off = false;
	practice.contact.reset();
	options().movement_refresh();
	practice.dummy.log(practice_row("dummy_offense_moves", index)
			.boolean("set", moves_set)
			.line());
}
