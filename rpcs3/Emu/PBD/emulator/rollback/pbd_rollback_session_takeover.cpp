// Replay takeover: the in-memory anchor from which the replay viewer's controller takes a side, its checkpoint and
// its restore, and the count of the lv2 calls that would make a rewind across them unsafe.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"

#include <unordered_set>

std::atomic<bool> g_pbd_takeover_anchor_live{false};

std::atomic<u64> g_pbd_takeover_lifecycle_syscalls{0};

std::atomic<u64> g_pbd_takeover_last_lifecycle_syscall{0};

#include "Emu/PBD/emulator/replay/pbd_takeover_restore_steps.h"

namespace
{
	constexpr bool pbd_takeover_changes_lv2_topology(u64 code) noexcept
	{
		// Execution-only calls such as SPU group start/join are absent: refuse only a rewind across a mutation the
		// journal cannot rebuild.
		switch (code)
		{
		case 41:
		case 44:
		case 45:
		case 50:
		case 51:
		case 52:
		case 53: // PPU thread lifecycle
		case 150:
		case 160:
		case 161:
		case 169:
		case 170:
		case 171:
		case 172: // raw/SPU creation
		case 174:
		case 175:
		case 177: // SPU group suspension or termination
		case 185:
		case 186:
		case 191:
		case 192:
		case 193:
		case 194: // SPU event/queue topology
		case 230:
		case 231:
		case 232:
		case 233: // isolated SPU lifecycle
		case 251:
		case 252: // all-thread event connections
		case 300:
		case 301:
		case 302:
		case 303:
		case 304:
		case 305:
		case 313: // VM mappings and locks
		case 324:
		case 325:
		case 326:
		case 327:
		case 328:
		case 329:
		case 330:
		case 331:
		case 332:
		case 333:
		case 334:
		case 335:
		case 336:
		case 337:
		case 339:
		case 341:
		case 342:
		case 345:
		case 348:
		case 349:
		case 350:
		case 362: // memory objects and mappings
			return true;
		default:
			return false;
		}
	}
} // namespace

void pbd_takeover_note_syscall(u64 code) noexcept
{
	if (!g_pbd_takeover_anchor_live.load(std::memory_order_relaxed))
		return;
	if (!pbd_takeover_changes_lv2_topology(code))
		return;
	g_pbd_takeover_last_lifecycle_syscall.store(code, std::memory_order_relaxed);
	g_pbd_takeover_lifecycle_syscalls.fetch_add(1, std::memory_order_relaxed);
}

void pbd::session_runtime::boundary::save_takeover_host()
{
	auto& s = playback.takeover.dispatch_slot;
	s.cursor = engine.direct_match.capture_cursor();
	s.consumer_offset = engine.consumer_offset;
	s.last_fight_index = engine.last_fight_index;
	s.previous_held = engine.previous_held;
	s.replay_round = playback.replay.round;
	s.replay_round_start = playback.replay.round_start;
	s.replay_was_fighting = playback.replay.was_fighting;
	s.replay_taken = playback.replay.taken;
	s.replay_control_port = playback.replay.control_port;
	s.session_segment = engine.session.segments.number;
	s.session_segment_index = engine.session.segments.index;
	s.session_segment_scene = engine.session.segments.scene;
	s.session_prev_segment_index = engine.session.segments.prev_index;
	s.session_prev_segment_scene = engine.session.segments.prev_scene;
	s.session_prev_segment_counter = engine.session.segments.prev_counter;
	s.session_segment_counter = engine.session.segments.counter;
	s.session_last_scene = engine.session.segments.last_scene;
	s.session_last_scene_valid = engine.session.segments.last_scene_valid;
	s.session_in_match = engine.session.in_match;
	s.session_matches = engine.session.matches;
	s.session_match_start = engine.session.match_start;
	s.session_scene0_since = engine.session.scene0_since;
	s.session_pending_end = engine.session.pending_end;
	s.battle_counter = initial_state().battle_counter;
	s.replay_pad = playback.replay.pad;
	s.replay_pad_prev = playback.replay.pad_prev;
	s.replay_start_clean = playback.replay.start_clean;
	s.session_leave_hold = engine.session.leave_hold;
	s.session_leave_next_source = engine.session.leave_next_source;
	s.session_leave_start_held = engine.session.leave_start_held;
	s.takeover_rounds_size = playback.takeover.rounds.size();
}

void pbd::session_runtime::boundary::load_takeover_host(const takeover_host_slot& s)
{
	engine.consumer_offset = s.consumer_offset;
	engine.last_fight_index = s.last_fight_index;
	engine.previous_held = s.previous_held;
	playback.replay.round = s.replay_round;
	playback.replay.round_start = s.replay_round_start;
	playback.replay.was_fighting = s.replay_was_fighting;
	playback.replay.taken = s.replay_taken;
	playback.replay.control_port = s.replay_control_port;
	engine.session.segments.number = s.session_segment;
	engine.session.segments.index = s.session_segment_index;
	engine.session.segments.scene = s.session_segment_scene;
	engine.session.segments.prev_index = s.session_prev_segment_index;
	engine.session.segments.prev_scene = s.session_prev_segment_scene;
	engine.session.segments.prev_counter = s.session_prev_segment_counter;
	engine.session.segments.counter = s.session_segment_counter;
	engine.session.segments.last_scene = s.session_last_scene;
	engine.session.segments.last_scene_valid = s.session_last_scene_valid;
	engine.session.in_match = s.session_in_match;
	engine.session.matches = s.session_matches;
	engine.session.match_start = s.session_match_start;
	engine.session.scene0_since = s.session_scene0_since;
	engine.session.pending_end = s.session_pending_end;
	initial_state().battle_counter = s.battle_counter;
	playback.replay.pad = s.replay_pad;
	playback.replay.pad_prev = s.replay_pad_prev;
	playback.replay.start_clean = s.replay_start_clean;
	engine.session.leave_hold = s.session_leave_hold;
	engine.session.leave_next_source = s.session_leave_next_source;
	engine.session.leave_start_held = s.session_leave_start_held;
	if (playback.takeover.rounds.size() > s.takeover_rounds_size)
		playback.takeover.rounds.resize(s.takeover_rounds_size);
}

// One in-memory anchor at boundary index: the static pages, the owner's context and the guards a restore compares, with the
// host slot sampled before this boundary's replay controls. Its journal starts empty; the write-fault handler fills it.
bool pbd::session_runtime::boundary::capture_anchor(takeover_anchor& a, u32 index, const takeover_host_slot& host,
	bool reserve_journal)
{
	a = {};
	auto& entry = a.checkpoint;
	try
	{
		entry.pages.resize(engine.checkpoint.checkpoint_pages.size() * 4096ull);
		if (reserve_journal)
		{
			a.journal_pages.reserve(4096);
			a.journal_bytes.reserve(4096ull * 4096);
			a.journal_index.reserve(4096);
		}
	}
	catch (...)
	{
		playback.takeover.refusal = "anchor_allocation_failed";
		return false;
	}
	bool pages_ok = false;
	if (engine.checkpoint.capture_pool)
		pages_ok = engine.checkpoint.capture_pool->run(entry.pages.data());
	else
		pages_ok = read_pages(engine.checkpoint.checkpoint_pages, entry.pages);
	std::array<be_t<u32>, 2> scene{};
	u32 counter = 0;
	if (!pages_ok || !read_word(counter_address, counter) ||
		!vm::try_access(pbd::supported_game::scene_address, scene.data(), sizeof(scene), false))
	{
		playback.takeover.refusal = "anchor_read_failed";
		return false;
	}
	a.index = index;
	a.match = engine.session.matches;
	a.frame = pbd::session_runtime::match_frame(engine, index);
	a.segment = engine.session.segments.number;
	a.scene = {u32{scene[0]}, u32{scene[1]}};
	a.battle_counter = initial_state().battle_counter;
	a.battle_anchor = engine.battle_clock.anchor;
	a.fault_remaps = engine.fault.remaps;
	a.lifecycle_syscalls = g_pbd_takeover_lifecycle_syscalls.load(std::memory_order_relaxed);
	a.fn_counters = pbd::fn_hook::takeover_counters();
	entry.valid = true;
	entry.index = index;
	entry.counter = counter;
	entry.voice_checkpoint_token = pbd::fn_hook::voice_checkpoint_token();
	entry.consumer_offset = engine.consumer_offset;
	entry.last_fight_index = engine.last_fight_index;
	entry.context = read_context(ppu);
	entry.previous_held = engine.previous_held;
	// Guest pages and PPU context are captured at the ordinary rollback ring's checkpoint. Keep the host-control state
	// saved before the boundary's replay action so a chosen side is not baked into the anchor.
	a.host = host;
	if (playback.replay.viewer_enabled || practice.rewind)
		a.frame_state = pbd::practice::native::frame_save();
	a.valid = true;
	return true;
}

bool pbd::session_runtime::boundary::capture_takeover(u32 index)
{
	if (!playback.replay.takeover_fast)
		return true;
	playback.takeover.capture_pending = false;
	auto& a = playback.takeover.keyframe;
	if (!capture_anchor(a, index, playback.takeover.capture_host, true))
		return false;
	if (practice.rewind)
		practice.capture_moment(a.practice_route);
	if (engine.history.practice_continuous)
	{
		engine.history.practice_anchor = {true, engine.tick_at(index), engine.match_at(index), engine.neutral_at(index),
			engine.start_executed_at(index), engine.history.practice_produced};
	}
	g_pbd_takeover_anchor_live.store(true, std::memory_order_release);
	const u32 audit_pages = playback.takeover.audit ? write_memdump(engine.checkpoint.capture_directory / fmt::format("memdump-%u", index)) : 0;
	const auto text = fmt::format("{\"type\":\"takeover_anchor\",\"boundary\":%u,\"match\":%u,\"frame\":%u,\"segment\":%u,\"static_pages\":%u,\"static_bytes\":%u,\"audit_pages\":%u}\n",
		index, a.match, a.frame, a.segment, engine.checkpoint.checkpoint_pages.size(), a.checkpoint.pages.size(), audit_pages);
	playback.replay.control_file.write(text.data(), text.size());
	if (practice.rewind)
		practice.moment_remembered();
	return true;
}

void pbd::session_runtime::boundary::request_takeover_capture(u32 index)
{
	if (!playback.replay.takeover_fast)
		return;
	save_takeover_host();
	playback.takeover.capture_host = playback.takeover.dispatch_slot;
	playback.takeover.capture_index = index;
	playback.takeover.capture_pending = true;
}

bool pbd::session_runtime::boundary::restore_takeover(const char* action, u32 side, u32 from)
{
	auto& a = playback.takeover.keyframe;
	takeover_anchor* const own[] = {&a};
	if (!restore_anchor(a, own, action, side, from))
		return false;
	a.journal_pages.clear();
	a.journal_bytes.clear();
	a.journal_index.clear();
	a.overflow = false;
	rewind_forget_after(a.index);
	return true;
}

// Restores anchor `a` from boundary `from`: undo journals oldest first, earliest copy wins, then a's static pages and
// context, then the one-boundary bridge with `side` driving the taken fighter.
bool pbd::session_runtime::boundary::restore_anchor(takeover_anchor& a, std::span<takeover_anchor* const> journals,
	const char* action, u32 side, u32 from)
{
	return takeover_restore_steps{*this, a, journals, action, side, from}.run();
}
