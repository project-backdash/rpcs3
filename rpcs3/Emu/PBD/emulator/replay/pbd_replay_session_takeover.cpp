// Replay takeover: the in-memory anchor from which the replay viewer's controller takes a side, its checkpoint and
// its restore, and the count of the lv2 calls that would make a rewind across them unsafe.
#include "stdafx.h"
#include "Emu/PBD/emulator/replay/pbd_takeover_restore_steps.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/session/pbd_json_words.h"

#include <algorithm>
#include <array>

using namespace pbd::session_runtime;

std::atomic<bool> g_pbd_takeover_anchor_live{false};

std::atomic<u64> g_pbd_takeover_lifecycle_syscalls{0};

std::atomic<u64> g_pbd_takeover_last_lifecycle_syscall{0};

namespace
{
	// The lv2 system calls a rewind cannot cross, in order: they create, end, connect or map something that the journal
	// cannot rebuild. Calls that only run what is there, such as an SPU group's start and join, are not among them.
	constexpr auto uncrossable_calls = std::to_array<u64>({
		41,  // _sys_ppu_thread_exit
		44,  // sys_ppu_thread_join
		45,  // sys_ppu_thread_detach
		50,  // sys_ppu_thread_stop
		51,  // sys_ppu_thread_restart
		52,  // _sys_ppu_thread_create
		53,  // sys_ppu_thread_start
		150, // sys_raw_spu_create_interrupt_tag
		160, // sys_raw_spu_create
		161, // sys_raw_spu_destroy
		169, // sys_spu_initialize
		170, // sys_spu_thread_group_create
		171, // sys_spu_thread_group_destroy
		172, // sys_spu_thread_initialize
		174, // sys_spu_thread_group_suspend
		175, // sys_spu_thread_group_resume
		177, // sys_spu_thread_group_terminate
		185, // sys_spu_thread_group_connect_event
		186, // sys_spu_thread_group_disconnect_event
		191, // sys_spu_thread_connect_event
		192, // sys_spu_thread_disconnect_event
		193, // sys_spu_thread_bind_queue
		194, // sys_spu_thread_unbind_queue
		230, // sys_isolated_spu_create
		231, // sys_isolated_spu_destroy
		232, // sys_isolated_spu_start
		233, // sys_isolated_spu_create_interrupt_tag
		251, // sys_spu_thread_group_connect_event_all_threads
		252, // sys_spu_thread_group_disconnect_event_all_threads
		300, // sys_vm_memory_map
		301, // sys_vm_unmap
		302, // sys_vm_append_memory
		303, // sys_vm_return_memory
		304, // sys_vm_lock
		305, // sys_vm_unlock
		313, // sys_vm_memory_map_different
		324, // sys_memory_container_create_dbg
		325, // sys_memory_container_destroy_dbg
		326, // sys_mmapper_allocate_fixed_address
		327, // sys_mmapper_enable_page_fault_notification
		328, // sys_mmapper_allocate_shared_memory_from_container_ext
		329, // sys_mmapper_free_shared_memory
		330, // sys_mmapper_allocate_address
		331, // sys_mmapper_free_address
		332, // sys_mmapper_allocate_shared_memory
		333, // sys_mmapper_set_shared_memory_flag
		334, // sys_mmapper_map_shared_memory
		335, // sys_mmapper_unmap_shared_memory
		336, // sys_mmapper_change_address_access_right
		337, // sys_mmapper_search_and_map
		339, // sys_mmapper_allocate_shared_memory_ext
		341, // sys_memory_container_create
		342, // sys_memory_container_destroy
		345, // sys_memory_container_destroy_parent_with_childs
		348, // sys_memory_allocate
		349, // sys_memory_free
		350, // sys_memory_allocate_from_container
		362, // sys_mmapper_allocate_shared_memory_from_container
	});
	static_assert(std::ranges::is_sorted(uncrossable_calls));

	// The host values a takeover takes back together with the game, each with its place in the slot. Saving and loading
	// both walk this list, so a value can only be in both or in neither.
	void each_takeover_value(rollback_engine& engine, replay_playback& playback, auto& slot, auto copy)
	{
		copy(engine.carried, slot.carried);
		copy(playback.replay.round, slot.replay_round);
		copy(playback.replay.was_fighting, slot.replay_was_fighting);
		copy(playback.replay.taken, slot.replay_taken);
		copy(playback.replay.control_port, slot.replay_control_port);
		copy(engine.session.segments.number, slot.session_segment);
		copy(engine.session.segments.index, slot.session_segment_index);
		copy(engine.session.segments.scene, slot.session_segment_scene);
		copy(engine.session.segments.prev_index, slot.session_prev_segment_index);
		copy(engine.session.segments.prev_scene, slot.session_prev_segment_scene);
		copy(engine.session.segments.prev_counter, slot.session_prev_segment_counter);
		copy(engine.session.segments.counter, slot.session_segment_counter);
		copy(engine.session.segments.last_scene, slot.session_last_scene);
		copy(engine.session.segments.last_scene_valid, slot.session_last_scene_valid);
		copy(engine.session.in_match, slot.session_in_match);
		copy(engine.session.matches, slot.session_matches);
		copy(engine.session.match_start, slot.session_match_start);
		copy(engine.session.scene0_since, slot.session_scene0_since);
		copy(engine.session.pending_end, slot.session_pending_end);
		copy(engine.start.battle_counter, slot.battle_counter);
		copy(playback.replay.pad, slot.replay_pad);
		copy(playback.replay.pad_prev, slot.replay_pad_prev);
		copy(engine.session.leave_hold, slot.session_leave_hold);
		copy(engine.session.leave_next_source, slot.session_leave_next_source);
		copy(engine.session.leave_start_held, slot.session_leave_start_held);
	}

	void write_takeover_anchor(auto& file, u32 index, const takeover_anchor& a, usz static_pages)
	{
		file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "takeover_anchor")
			        .integer("boundary", index)
			        .integer("match", a.match)
			        .integer("frame", a.frame)
			        .integer("segment", a.segment)
			        .integer("static_pages", static_pages)
			        .integer("static_bytes", a.checkpoint.pages.size())
			        .line();
			});
	}

	void write_remember_fallback(auto& file, u32 index, const char* reason)
	{
		file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "practice_remember_fallback")
			        .integer("boundary", index)
			        .string("reason", reason)
			        .line();
			});
	}

	// The pages the tick armed and the remaps it saw, as journal lines; taking them empties both notes.
	std::string take_protection_rows(auto& notes)
	{
		std::string rows;
		if (const auto pages = std::exchange(notes.armed_pages, {}); !pages.empty())
			rows = pbd::correction_journal::arm_line(pages);
		for (const auto& change : notes.remaps)
			rows += pbd::correction_journal::remap_line(change);
		notes.remaps.clear();
		return rows;
	}

	void write_takeover_bridge(auto& file, u32 to, u32 from, const update_sample& row, u32 next_index)
	{
		file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "takeover_bridge")
			        .integer("to", to)
			        .integer("from", from)
			        .boolean("completed", row.completed)
			        .value("failure", nullable_quoted(row.failure))
			        .integer("next", next_index)
			        .line();
			});
	}
} // namespace

void pbd_takeover_note_syscall(u64 code) noexcept
{
	if (!g_pbd_takeover_anchor_live.load(std::memory_order_relaxed))
		return;
	if (!std::ranges::binary_search(uncrossable_calls, code))
		return;
	g_pbd_takeover_last_lifecycle_syscall.store(code, std::memory_order_relaxed);
	g_pbd_takeover_lifecycle_syscalls.fetch_add(1, std::memory_order_relaxed);
}

void pbd::session_runtime::replay_session::save_takeover_host()
{
	auto& slot = playback.takeover.dispatch_slot;
	slot.cursor = engine.direct_match.capture_cursor();
	each_takeover_value(engine, playback, slot, [](const auto& live, auto& kept)
		{
			kept = live;
		});
}

// The restore puts the direct match's cursor back itself, because that can fail.
void pbd::session_runtime::replay_session::load_takeover_host(const takeover_host_slot& slot)
{
	each_takeover_value(engine, playback, slot, [](auto& live, const auto& kept)
		{
			live = kept;
		});
}

// One in-memory anchor at boundary index: the static pages, the owner's context and the guards a restore compares, with the
// host slot sampled before this boundary's replay controls. Its journal starts empty; the write-fault handler fills it.
bool pbd::session_runtime::replay_session::capture_anchor(takeover_anchor& a, u32 index, const takeover_host_slot& host)
{
	a = {};
	auto& entry = a.checkpoint;
	try
	{
		entry.pages.resize(engine.checkpoint.pages.bytes());
		a.journal.prepare();
	}
	catch (const std::bad_alloc&)
	{
		playback.takeover.refusal = pbd::replay_takeover::refusal::anchor_allocation_failed;
		return false;
	}
	const bool pages_ok = engine.checkpoint.pages.copy(entry.pages.data());
	std::array<be_t<u32>, 2> scene{};
	u32 counter = 0;
	if (!pages_ok || !read_word(counter_address, counter) ||
		!pbd::guest_memory::read_array(pbd::supported_game::scene_address, scene))
	{
		playback.takeover.refusal = pbd::replay_takeover::refusal::anchor_read_failed;
		return false;
	}
	a.index = index;
	a.match = engine.session.matches;
	a.frame = pbd::session_runtime::match_frame(engine, index);
	a.segment = engine.session.segments.number;
	a.scene = {u32{scene[0]}, u32{scene[1]}};
	a.battle_counter = engine.start.battle_counter;
	a.battle_anchor = engine.battle_clock.anchor();
	a.fault_remaps = engine.writes.counts().remaps;
	a.lifecycle_syscalls = g_pbd_takeover_lifecycle_syscalls.load(std::memory_order_relaxed);
	a.fn_counters = pbd::fn_hook::takeover_counters();
	entry.valid = true;
	entry.index = index;
	entry.counter = counter;
	entry.voice_checkpoint_token = pbd::fn_hook::voice_checkpoint_token();
	entry.carried = engine.carried;
	entry.context = read_context(ppu);
	// Guest pages and PPU context are captured at the ordinary rollback ring's checkpoint. Keep the host-control state
	// saved before the boundary's replay action so a chosen side is not baked into the anchor.
	a.host = host;
	if (playback.replay.controls || practice.enabled)
		a.frame_state = pbd::practice::native::frame_save();
	return true;
}

bool pbd::session_runtime::replay_session::capture_takeover(u32 index)
{
	if (!playback.replay.takeover_fast)
		return true;
	playback.takeover.capture_pending = false;
	auto& a = playback.takeover.keyframe;
	if (!capture_anchor(a, index, playback.takeover.capture_host))
		return false;
	if (practice.enabled)
		practice.capture_moment(a.practice_route);
	if (engine.rows.practice_continuous)
	{
		engine.rows.practice_anchor = {true, engine.rows.tick_at(index), engine.rows.match_at(index), engine.rows.neutral_at(index),
			engine.rows.start_executed_at(index), engine.rows.owner_totals};
	}
	g_pbd_takeover_anchor_live.store(true, std::memory_order_release);
	write_takeover_anchor(playback.replay.control_file, index, a, engine.checkpoint.pages.addresses().size());
	if (practice.enabled)
		practice.moment_remembered();
	return true;
}

void pbd::session_runtime::replay_session::request_takeover_capture(u32 index)
{
	if (!playback.replay.takeover_fast)
		return;
	save_takeover_host();
	playback.takeover.capture_host = playback.takeover.dispatch_slot;
	playback.takeover.capture_index = index;
	playback.takeover.capture_pending = true;
}

bool pbd::session_runtime::replay_session::restore_takeover(pbd::replay_takeover::action action, pbd::replay_takeover::owner next, u32 from)
{
	auto& a = playback.takeover.keyframe;
	takeover_anchor* const own[] = {&a};
	if (!restore_anchor(a, own, action, next, from))
		return false;
	a.journal.clear();
	rewind_forget_after(a.index);
	return true;
}

// Restores anchor `a` from boundary `from`: undo journals oldest first, earliest copy wins, then a's static pages and
// context, then the one-boundary bridge, after which `next` goes on.
bool pbd::session_runtime::replay_session::restore_anchor(takeover_anchor& a, std::span<takeover_anchor* const> journals,
	pbd::replay_takeover::action action, pbd::replay_takeover::owner next, u32 from)
{
	return takeover_restore_steps{*this, a, journals, action, next, from}.run();
}

void pbd::session_runtime::replay_session::finish_takeover_capture(u32 index, tick_sample& tick, update_sample& row)
{
	auto& take = playback.takeover;
	const bool saved = capture_takeover(index);
	if (practice.enabled)
	{
		if (!saved)
		{
			write_remember_fallback(playback.replay.control_file, index, name(take.refusal));
			practice.position_remembered();
		}
		return;
	}
	if (take.phase != pbd::replay_takeover::phase::controlling || take.start != index || !take.port)
		return;
	// The cursor sampled the recording. Commit the side and release its result gate only now, before injection.
	if (saved && (take.null_input || !engine.direct_match.enabled()))
		return;
	if (saved && engine.direct_match.set_continuation(engine.generation, static_cast<pbd::replay_continuation>(take.port)))
	{
		tick.gate_hold = 0;
		pbd::fn_hook::gate_hold.store(0, std::memory_order_release);
		return;
	}
	if (!take.null_input)
	{
		const u32 side = take.port - 1;
		row.raw[side] = take.recorded_word;
		playback.replay.viewer_history[side].update(index, row.raw[side]);
#ifdef PBD_DIAGNOSTIC_BUILD
		auto& values = engine.diagnostic.replay.values;
		if (playback.replay.session_replay && index < values.size())
			values[index] = row.raw[0] | (u32{row.raw[1]} << 16);
#endif
	}
	playback.replay.taken = take.capture_host.replay_taken;
	playback.replay.control_port = take.capture_host.replay_control_port;
	take.phase = pbd::replay_takeover::phase::watching;
	take.port = take.start = take.start_frame = take.deadline = 0;
	take.auto_start = false;
	pbd_session_log.warning("Replay: no return point at boundary %u, continuing the recording.", index);
}

void pbd::session_runtime::replay_session::capture_checkpoints(u32 index, tick_sample& tick, update_sample& row)
{
	// Finish the requested takeover anchor at the same point as the production rollback checkpoint.
	// Its since-anchor write journal is armed immediately below, before guest execution resumes.
	if (playback.takeover.capture_pending && playback.takeover.capture_index == index)
		finish_takeover_capture(index, tick, row);
	// A replay rewind checkpoint asked for at this boundary (rewind_schedule); its journal is armed just below too.
	if (playback.rewind.capture_pending && playback.rewind.capture_index == index)
		rewind_capture(index);
	if (!playback.replay.takeover_fast)
		return;
	const bool keep_armed = engine.session.in_match &&
	                        (playback.takeover.fault_armed || tick.fight ||
								playback.takeover.keyframe.checkpoint.valid || !playback.rewind.points.empty());
	if (!keep_armed)
		rewind_clear();
	const bool was_armed = engine.writes.armed();
	engine.writes.begin_tick(index, nullptr, keep_armed, tick);
	if (keep_armed)
	{
		playback.takeover.fault_armed = true;
	}
	else if (was_armed)
	{
		playback.takeover.fault_armed = false;
		playback.takeover.keyframe.checkpoint.valid = false;
		g_pbd_takeover_anchor_live.store(false, std::memory_order_release);
	}
	playback.replay.control_file.write_row([&]
		{
			return take_protection_rows(engine.writes.boundary_notes());
		});
}

void pbd::session_runtime::replay_session::complete_takeover_bridge(const update_sample& row)
{
	if (playback.takeover.bridge.active)
	{
		const u32 completed = engine.reexecution.index();
		const auto next = playback.takeover.bridge.next;
		engine.next_index = completed + 1;
		engine.correction.window.stop(); // no boundary closes and records it
		engine.correction.enabled = playback.takeover.bridge.saved_correct;
		playback.takeover.bridge.active = false;
		switch (next)
		{
		case pbd::replay_takeover::owner::practice:
			playback.takeover.phase = pbd::replay_takeover::phase::watching;
			playback.takeover.port = 0;
			playback.replay.control_port = 0;
			playback.replay.taken = false;
			playback.takeover.null_input = false;
			practice.complete_restore_bridge();
			break;
		case pbd::replay_takeover::owner::left:
		case pbd::replay_takeover::owner::right:
			playback.takeover.phase = pbd::replay_takeover::phase::controlling;
			playback.takeover.port = playback.replay.control_port = static_cast<u32>(next);
			playback.replay.taken = true;
			playback.takeover.start = completed;
			playback.takeover.start_frame = playback.takeover.keyframe.frame;
			playback.takeover.match = playback.takeover.keyframe.match;
			playback.takeover.deadline = completed + playback.takeover.frames;
			break;
		case pbd::replay_takeover::owner::recording:
			playback.takeover.phase = pbd::replay_takeover::phase::watching;
			playback.takeover.port = 0;
			playback.replay.control_port = 0;
			playback.replay.taken = playback.takeover.bridge.taken;
			playback.takeover.null_input = false;
			playback.takeover.keyframe.checkpoint.valid = false;
			// Rewind checkpoints still compare the lifecycle count, so it keeps counting while they exist.
			g_pbd_takeover_anchor_live.store(!playback.rewind.points.empty(), std::memory_order_release);
			break;
		}
		write_takeover_bridge(playback.replay.control_file, completed, playback.takeover.bridge.from, row, engine.next_index);
		if (!practice.enabled && row.completed && !row.failure)
		{
			const bool fighting = engine.session.in_match && engine.carried.last_fight_index + 1 == engine.next_index;
			replay_steps steps{*this, engine.next_index, fighting};
			steps.log_event("take", static_cast<s32>(playback.replay.control_port));
			steps.publish();
		}
	}
}
