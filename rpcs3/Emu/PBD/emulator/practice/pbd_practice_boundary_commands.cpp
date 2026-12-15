#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "pbd_dummy_move_runtime.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/practice/pbd_practice_frames.h"
#include "pbd_practice_start.h"

namespace start = pbd::practice::start;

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
		practice_dummy_log(fmt::format("{\"type\":\"practice_stage_load\",\"boundary\":%u,\"progress\":%u}\n",
			index, static_cast<u32>(load)));
	if (load == pbd::practice::stage::progress::invalid || load == pbd::practice::stage::progress::timed_out)
	{
		log_error("Practice stage load did not reach the requested fight.");
		Emu.CallFromMainThread([]()
			{
				Emu.Kill(true, false);
			});
		return replay_control_result::stopped;
	}
	if (load == pbd::practice::stage::progress::complete)
	{
		practice.native.screen = 0;
		practice.dummy.ignore_until_release = true;
	}

	return std::nullopt;
}

void pbd::session_runtime::practice_control_steps::scripted_recording()
{
#ifdef PBD_DIAGNOSTIC_BUILD
	const u32 offset = engine.session.in_match ? index - engine.session.match_start : 0;
	if (practice.dummy.enabled && engine.session.in_match && practice.native.pause_valid && practice.dummy.test.start != umax)
	{
		if (!practice.dummy.test.started && offset >= practice.dummy.test.start)
		{
			practice.dummy.test.started = true;
			practice_dummy_start_record(index);
			practice.dummy.ignore_until_release = false;
		}
		if (practice.dummy.test.started && !practice.dummy.test.stopped && offset >= practice.dummy.test.stop)
		{
			practice.dummy.test.stopped = true;
			practice_dummy_stop_record(index, "scripted");
			practice_dummy_accept(index);
			practice.dummy.ignore_until_release = false;
		}
		if (!practice.dummy.test.complete && offset >= practice.dummy.test.end)
		{
			practice.dummy.test.complete = true;
			const auto& slot = practice.dummy.slots[0];
			practice_dummy_log(fmt::format("{\"type\":\"dummy_test_complete\",\"boundary\":%u,\"frames\":%u,\"cycles\":%u}\n", index, slot.frames.size(), practice.dummy.cycles));
		}
	}
#endif
	if (practice.dummy.enabled && practice.dummy.state == dummy_state::recording && practice.dummy.pending.words.size() >= 1800)
		practice_dummy_stop_record(index, "cap");
}

void pbd::session_runtime::practice_control_steps::update_dummy_moves()
{
	{
		const auto native = pbd::practice::native::inspect(true);
		auto* memory = practice_memory;
		practice.move_bank.bind_callbacks();
		pbd::practice::dummy_move::boundary(practice.move_bank.get(), ppu, {practice.offense.counted, practice.offense.times},
			practice.dummy.enabled && practice.view.fight_live && !match.peer.enabled && native.practice,
			// Moves are Offense's Action After a Hit or Block: they play only in Offense, and SELECT+Circle turns them off.
			(practice.dummy.state == dummy_state::idle ||
				(practice.dummy.state == dummy_state::playing && !practice.dummy.preview)) &&
				!practice.lessons.controls_dummy() &&
				practice.training_mode == pbd::practice::training_mode::offense && !practice.offense.movement_off,
			practice.native.paused || practice.menu.open || engine.game_overlay.claim ||
				practice.restart.reset_request.has_value() || !practice.native.pause_valid,
			native.port ^ 1u, practice.boundary_counter, practice.frame_advanced, memory ? &memory->files : nullptr,
			[&](u32 slot) -> std::optional<std::vector<u16>>
			{
				if (slot >= practice.dummy.slots.size())
					return {};
				const auto input_sequence = practice_slot_frames(practice.dummy.slots[slot]);
				if (input_sequence.empty())
					return {};
				return std::vector<u16>(input_sequence.begin(), input_sequence.end());
			});
		// Moves set or cleared from the launcher's move picker change Offense's Action After a Hit or Block: the row is Moves
		// exactly while moves are set.
		if (const bool moves_set = practice.move_bank.get().link.reactions.enabled();
			moves_set != (practice.offense.after == pbd::practice::after_contact::moves))
		{
			practice.offense.after = moves_set ? pbd::practice::after_contact::moves : pbd::practice::after_contact::none;
			practice.offense.movement_off = false;
			practice.contact.watching = false;
			practice.contact.ready = false;
			practice.contact.reaction_count.reset();
			practice_movement_refresh();
			practice_dummy_log(fmt::format("{\"type\":\"dummy_offense_moves\",\"boundary\":%u,\"set\":%s}\n", index, json_bool(moves_set)));
		}
		if (practice_move_reactions_on() && practice.dummy.state == dummy_state::playing && !practice.dummy.preview)
			practice_dummy_stop_playback(index, "move_reactions");
		// Slots with moves read their next move from the dummy's list once it is loaded (again).
		practice_slot_moves_refresh();
		pbd::practice::dummy_move::consume_events(practice.move_bank.get(), [&](const auto& event)
			{
				practice_dummy_log(fmt::format("{\"type\":\"dummy_move\",\"event\":%u,\"counter\":%u,\"id\":%u,\"variant\":%u,\"value\":%u}\n",
					event.kind, event.counter, event.id, event.variant, event.value));
			});
	}
}
