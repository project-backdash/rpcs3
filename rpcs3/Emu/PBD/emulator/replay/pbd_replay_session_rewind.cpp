// Replay rewind: capture at the production checkpoint point, and rewinds, fast forwards and round jumps through
// restore_anchor. Fast forward changes nothing the game computes.
#include "stdafx.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/RSX/Overlays/overlay_message.h"

namespace
{
	std::vector<pbd::replay_rewind::point> rewind_points_of(const pbd::session_runtime::replay_playback& playback)
	{
		std::vector<pbd::replay_rewind::point> out;
		out.reserve(playback.rewind.points.size());
		for (const auto& p : playback.rewind.points)
			out.push_back({p->anchor.index, p->anchor.match, p->anchor.frame, p->round, p->pinned, p->bytes});
		return out;
	}

	// What one checkpoint holds in memory: its static pages, its journal and the journal's index.
	template <typename Anchor>
	u64 anchor_bytes(const Anchor& a)
	{
		return a.checkpoint.pages.capacity() + a.journal.storage_bytes() + 4096;
	}

	u64 kept_bytes(const pbd::session_runtime::replay_playback& playback)
	{
		u64 total = 0;
		for (const auto& p : playback.rewind.points)
			total += p->bytes;
		return total;
	}

	// The compression worker still holds what this checkpoint is made of.
	bool being_packed(const pbd::session_runtime::rewind_point& point)
	{
		return point.sealed && !point.sealed->ready.load(std::memory_order_acquire);
	}

	template <typename Point>
	bool materialize(Point& point, bool static_pages = true)
	{
		if (!point.sealed)
			return true;
		point.sealed->wait();
		if (!point.journal_loaded)
		{
			std::vector<u8> journal;
			if (!point.sealed->journal.expand(journal))
				return false;
			point.anchor.journal.bytes = std::move(journal);
			point.sealed->journal.bytes = std::vector<u8>{};
			point.journal_loaded = true;
		}
		if (static_pages)
		{
			std::vector<u8> pages;
			if (!point.sealed->pages.expand(pages))
				return false;
			point.anchor.checkpoint.pages = std::move(pages);
			point.sealed.reset();
		}
		point.bytes = anchor_bytes(point.anchor) + (point.sealed ? point.sealed->bytes() : 0);
		return true;
	}

	// Reserve before the guest resumes. An allocation failure here can still refuse a rewind safely.
	bool resume_journal(pbd::session_runtime::rewind_point& point)
	{
		try
		{
			point.anchor.journal.prepare();
			point.bytes = anchor_bytes(point.anchor);
			return true;
		}
		catch (const std::bad_alloc&)
		{
			point.bytes = anchor_bytes(point.anchor);
			return false;
		}
	}

	void write_capture_refused(auto& file, u32 index, const char* reason)
	{
		const auto text = pbd::json::object_writer{}
		                      .string("type", "rewind_capture_refused")
		                      .integer("boundary", index)
		                      .string("reason", reason)
		                      .line();
		file.write(text.data(), text.size());
	}

	void write_rewind_point(auto& file, u32 index, const pbd::session_runtime::rewind_point& newest, usz points, u64 total, u32 evictions)
	{
		const auto text = pbd::json::object_writer{}
		                      .string("type", "rewind_point")
		                      .integer("boundary", index)
		                      .integer("frame", newest.anchor.frame)
		                      .integer("round", newest.round)
		                      .boolean("pinned", newest.pinned)
		                      .integer("points", points)
		                      .integer("mib", total >> 20)
		                      .integer("evictions", evictions)
		                      .line();
		file.write(text.data(), text.size());
	}

	void write_rewind_restore(auto& file, u32 to, u32 frame, u32 from, u32 asked_frame, u32 asked_round, usz points, usz tries)
	{
		const auto text = pbd::json::object_writer{}
		                      .string("type", "rewind_restore")
		                      .integer("to", to)
		                      .integer("frame", frame)
		                      .integer("from", from)
		                      .integer("asked_frame", asked_frame)
		                      .integer("asked_round", asked_round)
		                      .integer("points", points)
		                      .integer("tries", tries)
		                      .line();
		file.write(text.data(), text.size());
	}
} // namespace

// At a first dispatch after round tracking: whether this boundary takes a checkpoint, with the host slot saved before
// tracking.
void pbd::session_runtime::replay_session::rewind_schedule(u32 index, bool fighting, bool round_start)
{
	if (!playback.rewind.enabled)
		return;
	if (playback.rewind.capture_pending && playback.rewind.capture_index != index)
		playback.rewind.capture_pending = false;
	if (playback.rewind.capture_pending)
		return;
	if (!playback.rewind.points.empty() && playback.rewind.points.back()->anchor.match != engine.session.matches)
		rewind_clear();
	const bool watching = engine.session.in_match && playback.takeover.phase == pbd::replay_takeover::phase::watching && playback.replay.control_port == 0;
	const bool have = !playback.rewind.points.empty();
	const u32 newest = have ? playback.rewind.points.back()->anchor.index : 0;
	// A round start seen again after a rewind to it already has its pinned checkpoint.
	const bool pinned = round_start && !pbd::replay_rewind::round_choice(rewind_points_of(playback), engine.session.matches, playback.replay.round);
	if (!pbd::replay_rewind::capture_due(watching, fighting, pinned, have, newest, index))
		return;
	playback.rewind.capture_pending = true;
	playback.rewind.capture_index = index;
	playback.rewind.capture_pinned = pinned;
	playback.rewind.capture_round = playback.replay.round;
	playback.rewind.capture_host = playback.rewind.dispatch_host;
}

// The new checkpoint becomes the newest, so the fault handler fills its journal; sealed predecessors go to the
// compression worker.
void pbd::session_runtime::replay_session::rewind_capture(u32 index)
{
	playback.rewind.capture_pending = false;
	std::unique_ptr<rewind_point> point;
	try
	{
		point = std::make_unique<rewind_point>();
	}
	catch (const std::bad_alloc&)
	{
		pbd_session_log.warning("Rewind checkpoint at boundary %u skipped: out of memory", index);
		return;
	}
	if (!capture_anchor(point->anchor, index, playback.rewind.capture_host))
	{
		write_capture_refused(playback.replay.control_file, index, name(playback.takeover.refusal));
		return;
	}
	point->round = playback.rewind.capture_round;
	point->pinned = playback.rewind.capture_pinned;
	point->bytes = anchor_bytes(point->anchor);
	try
	{
		playback.rewind.points.push_back(std::move(point));
	}
	catch (const std::bad_alloc&)
	{
		pbd_session_log.warning("Rewind checkpoint at boundary %u skipped: out of memory", index);
		return;
	}
	playback.rewind.captures++;
	g_pbd_takeover_anchor_live.store(true, std::memory_order_release);
	compress_rewind_points();
	const u64 total = trim_rewind_points(kept_bytes(playback));
	playback.rewind.bytes = total;
	if (playback.rewind.captures % 30 == 1 || playback.rewind.points.back()->pinned)
	{
		const auto& newest = *playback.rewind.points.back();
		write_rewind_point(playback.replay.control_file, index, newest, playback.rewind.points.size(), total, playback.rewind.evictions);
	}
}

void pbd::session_runtime::replay_session::rewind_clear()
{
	playback.rewind.capture_pending = false;
	if (playback.rewind.points.empty())
		return;
	playback.rewind.points.clear();
	playback.rewind.bytes = 0;
}

// A Take Control bookmark at boundary `index` was restored: later checkpoints describe moments this replay no longer
// holds. The newest one kept stays valid; its journal already holds every page first written since it.
void pbd::session_runtime::replay_session::rewind_forget_after(u32 index)
{
	while (!playback.rewind.points.empty() && playback.rewind.points.back()->anchor.index > index)
	{
		playback.rewind.bytes -= std::min(playback.rewind.bytes, playback.rewind.points.back()->bytes);
		playback.rewind.points.pop_back();
	}
	if (playback.rewind.points.empty())
		return;
	auto& latest = *playback.rewind.points.back();
	playback.rewind.bytes -= std::min(playback.rewind.bytes, latest.bytes);
	if (!materialize(latest) || !resume_journal(latest))
		latest.anchor.journal.overflow = true;
	playback.rewind.bytes += latest.bytes;
}

// Restores the checkpoint for `frame` of `match`; one a guard refuses gives way to the next later one. Refusals after
// the guest was touched end the attempt.
bool pbd::session_runtime::replay_session::rewind_restore(u32 match_number, u32 frame, u32 round, u32 from, bool exact)
{
	if (!playback.rewind.enabled || playback.rewind.points.empty())
		return false;
	const auto points = rewind_points_of(playback);
	auto choice = round ? pbd::replay_rewind::round_choice(points, match_number, round) : std::nullopt;
	if (!choice)
		choice = pbd::replay_rewind::restore_choice(points, match_number, frame, exact);
	if (!choice)
		return false;
	for (usz k = *choice, tries = 0; k < playback.rewind.points.size() && tries < 8; k++, tries++)
	{
		auto& target = playback.rewind.points[k]->anchor;
		if (target.index >= from || (exact && target.frame > frame))
			break;
		std::vector<takeover_anchor*> journals;
		pbd::replay_rewind::journal_coverage coverage;
		for (usz j = k; j < playback.rewind.points.size(); j++)
		{
			auto& point = *playback.rewind.points[j];
			const bool needed = coverage.include(point.anchor.journal.pages);
			if (j != k && !needed && !point.anchor.journal.overflow)
				continue;
			if (!materialize(point, j == k))
			{
				playback.takeover.refusal = pbd::replay_takeover::refusal::checkpoint_decode_failed;
				return false;
			}
			journals.push_back(&playback.rewind.points[j]->anchor);
		}
		if (!resume_journal(*playback.rewind.points[k]))
		{
			playback.takeover.refusal = pbd::replay_takeover::refusal::anchor_allocation_failed;
			return false;
		}
		if (!restore_anchor(target, journals, pbd::replay_takeover::action::rewind, pbd::replay_takeover::owner::recording, from))
		{
			if (engine.session.pending_end == guard_failed || !later_checkpoint_may_do(playback.takeover.refusal))
				return false;
			continue;
		}
		while (playback.rewind.points.size() > k + 1)
			playback.rewind.points.pop_back();
		target.journal.clear();
		playback.rewind.points[k]->bytes = anchor_bytes(target);
		playback.rewind.bytes = kept_bytes(playback);
		// Take Control's anchor described a moment after this one, and its journal the pages written since.
		playback.takeover.keyframe.journal = {};
		playback.takeover.keyframe.valid = false;
		write_rewind_restore(playback.replay.control_file, target.index, target.frame, from, frame, round,
			playback.rewind.points.size(), tries + 1);
		return true;
	}
	return false;
}

// The fast forward to `frame` of `match`: the recorded inputs run at the fast vblank rate with the sound off.
void pbd::session_runtime::replay_steps::begin_fast_to(u32 match_number, u32 frame)
{
	set_pause(false);
	set_speed(0);
	playback.replay.fast.to_match = match_number;
	playback.replay.fast.to_frame = frame;
	start_replay_fast(engine.pacing, playback);
}

// Show `frame` of the current match: forward by running fast to it, backward by restoring the checkpoint at or before it and
// running fast from there. The newest target replaces any earlier one; a paused replay is paused again on arrival.
void pbd::session_runtime::replay_steps::seek_to(u32 frame, bool exact)
{
	if (!engine.session.in_match || !playback.rewind.enabled)
	{
		rsx::overlays::queue_message(std::string(engine.session.in_match ?
													 "Seeking is unavailable here. Use frame steps or reopen the replay." :
													 "Seeking is available once the replay reaches the fight."),
			3'000'000);
		return;
	}
	if (playback.takeover.phase != pbd::replay_takeover::phase::watching || playback.replay.control_port)
		return;
	const u32 match_number = engine.session.matches;
	const u32 now = pbd::session_runtime::match_frame(engine, index);
	const bool paused_after = playback.rewind.seeking ? playback.rewind.pause_after : playback.replay.paused;
	if (frame == now && !playback.rewind.seeking)
		return;
	if (frame < now)
	{
		// The restore resets the controller to wait for a release; a held Left must keep repeating instead.
		const u16 held = playback.replay.pad_prev;
		const auto repeat = playback.replay.viewer.seek_repeat;
		// The restore bridge executes its checkpoint's input once before returning to controls. Start strictly before an
		// exact target, so a back step onto a checkpoint cannot overshoot it by one frame.
		if (!rewind_restore(match_number, exact && frame ? frame - 1 : frame, 0, index, exact))
		{
			if (engine.session.pending_end == guard_failed)
				return;
			log_event("seek_refused", static_cast<s32>(frame));
			rsx::overlays::queue_message(std::string("That moment cannot be restored. Try a later point or reopen the replay."), 3'000'000);
			return;
		}
		drop_replay_fast(playback);
		playback.replay.pad_prev = held;
		playback.replay.viewer.previous = held;
		playback.replay.viewer.release_required = false;
		playback.replay.viewer.seek_repeat = repeat;
		playback.takeover.ignore_pad_until_release = false;
		const u32 landed = playback.rewind.points.back()->anchor.frame;
		if (frame > landed)
			begin_fast_to(match_number, frame);
	}
	else
		begin_fast_to(match_number, frame);
	playback.rewind.seeking = true;
	playback.rewind.seek_match = match_number;
	playback.rewind.seek_frame = frame;
	playback.rewind.pause_after = paused_after;
	log_event("seek", static_cast<s32>(frame));
}

// Rewind / fast forward by `delta` frames from the pending target, so repeated presses add up. A forward step stops a second
// before the recording runs out, since the replay ends with its inputs.
void pbd::session_runtime::replay_steps::seek_by(s32 delta)
{
	if (!engine.session.in_match)
	{
		rsx::overlays::queue_message(std::string("Seeking is available once the replay reaches the fight."), 3'000'000);
		return;
	}
	const u32 now = pbd::session_runtime::match_frame(engine, index);
	const u32 base = playback.rewind.seeking && playback.rewind.seek_match == engine.session.matches ? playback.rewind.seek_frame : now;
	u32 last = now;
	if (engine.direct_match.enabled())
	{
		const u32 count = engine.direct_match.input_count(), position = engine.direct_match.position();
		if (count > position + pbd::replay_rewind::spacing)
			last = now + (count - position - pbd::replay_rewind::spacing);
	}
	else if (engine.rows.extent() > index + pbd::replay_rewind::spacing)
		last = now + static_cast<u32>(engine.rows.extent() - index - pbd::replay_rewind::spacing);
	seek_to(pbd::replay_rewind::step_target(base, delta, std::max(last, base)), delta == -1);
}

// The start of `round` of the current match: rebuild from the recorded inputs, using a watched round's pinned checkpoint
// when going back. A recording without a complete round initializer must replay the preceding inputs.
void pbd::session_runtime::replay_steps::go_to_round(u32 round)
{
	if (!engine.session.in_match || !round || playback.takeover.phase != pbd::replay_takeover::phase::watching || playback.replay.control_port)
		return;
	if (engine.direct_match.enabled())
	{
		if (!engine.direct_match.round_frame(round))
		{
			log_event("round_refused", static_cast<s32>(round));
			rsx::overlays::queue_message(std::string("This replay has no recorded start for that round."), 3'000'000);
			return;
		}
	}
	const u32 match_number = engine.session.matches;
	const bool paused_after = playback.rewind.seeking ? playback.rewind.pause_after : playback.replay.paused;
	if (round > playback.replay.round)
	{
		if (playback.replay.fast.active)
			return;
		begin_fast_to(0, 0);
		playback.takeover.next_round = round;
		playback.takeover.next_match = match_number;
		playback.rewind.seeking = true;
		playback.rewind.seek_match = match_number;
		playback.rewind.seek_frame = pbd::session_runtime::match_frame(engine, index);
		playback.rewind.pause_after = paused_after;
		log_event("round", static_cast<s32>(round));
		return;
	}
	const auto* row = pbd::replay_viewer::find_round(playback.replay.viewer_rounds, match_number, round);
	const u32 frame = row ? row->fight : 0;
	const u16 held = playback.replay.pad_prev;
	if (!rewind_restore(match_number, frame, round, index))
	{
		if (engine.session.pending_end == guard_failed)
			return;
		log_event("round_refused", static_cast<s32>(round));
		rsx::overlays::queue_message(std::string("That round cannot be restored here. Keep watching or reopen the replay."), 3'000'000);
		return;
	}
	drop_replay_fast(playback);
	playback.replay.pad_prev = held;
	playback.replay.viewer.barrier(held);
	playback.rewind.seeking = true;
	playback.rewind.seek_match = match_number;
	playback.rewind.seek_frame = playback.rewind.points.back()->anchor.frame;
	playback.rewind.pause_after = paused_after;
	log_event("round", static_cast<s32>(round));
}

// L3 / R3: take that side now. In a fight the attempt starts at this boundary, from a bookmark of it; before one (an intro)
// it starts at the round's first fight boundary.
void pbd::session_runtime::replay_steps::take_over(u32 side)
{
	if (side != 1 && side != 2)
		return;
	if (!playback.replay.takeover || !engine.session.in_match)
	{
		log_event("take_refused", static_cast<s32>(side));
		rsx::overlays::queue_message(std::string("Take Control is unavailable at this moment. Try once the fight starts."), 3'000'000);
		return;
	}
	playback.takeover.null_input = false;
	playback.rewind.seeking = false;
	if (fighting_now)
	{
		playback.takeover.auto_start = false;
		start_takeover(side);
	}
	else
	{
		arm_takeover(side);
		playback.takeover.auto_start = true;
	}
}

// While a seek runs fast: Left / Right still move its target (newest wins), so holding either keeps going. Returns true
// when a restore made at this boundary must leave the dispatch.
bool pbd::session_runtime::replay_steps::seek_poll()
{
	const auto input = read_controls();
	const u16 pad = input.word;
	const u16 pressed = static_cast<u16>(pad & ~playback.replay.viewer.previous);
	playback.replay.pad_prev = pad;
	playback.replay.pad = 0;
	playback.replay.viewer.previous = pad;
	// Up held through the seek is no fresh HUD press once it ends.
	playback.replay.viewer.hud_previous = input.hud;
	constexpr u16 left = pbd::replay_viewer::left, right = pbd::replay_viewer::right;
	const u16 step = playback.replay.viewer.seek_repeat.poll(pad, pressed, left | right, pbd::steady_ms());
	if (step == left)
		seek_by(-static_cast<s32>(pbd::replay_rewind::step_frames));
	else if (step == right)
		seek_by(static_cast<s32>(pbd::replay_rewind::step_frames));
	return playback.takeover.redispatch;
}

// The in-game Settings menu (Esc) pauses the replay while it is open, and closing it resumes. The
// time-up prompt keeps its own pause.
void pbd::session_runtime::replay_steps::settings_pause()
{
	const bool claimed = pbd::settings_menu::claimed();
	const bool prompt = playback.takeover.phase == pbd::replay_takeover::phase::end_prompt;
	if (claimed && !playback.rewind.settings_paused && !playback.replay.paused && !prompt)
	{
		playback.rewind.settings_paused = true;
		set_pause(true);
		log_event("settings_pause", 1);
	}
	else if (!claimed && playback.rewind.settings_paused)
	{
		playback.rewind.settings_paused = false;
		if (playback.replay.paused && !prompt)
			set_pause(false);
		log_event("settings_pause", 0);
	}
}

void pbd::session_runtime::replay_session::compress_rewind_points()
{
	if (!playback.rewind.compressor)
		try
		{
			playback.rewind.compressor = std::make_unique<pbd::replay_checkpoint::compressor>();
		}
		catch (...)
		{
			// Checkpoints stay uncompressed, so the memory budget holds fewer of them; the next capture tries again.
			pbd_session_log.warning("Rewind compression unavailable: %s", pbd::current_exception_text());
		}
	for (usz k = 0; k + 1 < playback.rewind.points.size(); ++k)
	{
		auto& previous = *playback.rewind.points[k];
		if (!previous.sealed && playback.rewind.compressor)
		{
			previous.anchor.journal.seal();
			previous.bytes = anchor_bytes(previous.anchor);
			previous.sealed = playback.rewind.compressor->submit(
				previous.anchor.checkpoint.pages, previous.anchor.journal.bytes);
			if (previous.sealed)
				previous.journal_loaded = false;
		}
		if (previous.sealed)
		{
			if (previous.sealed->ready.load(std::memory_order_acquire))
				previous.bytes = anchor_bytes(previous.anchor) + previous.sealed->bytes();
		}
	}
}

u64 pbd::session_runtime::replay_session::trim_rewind_points(u64 total)
{
	// Thin out: fold the chosen checkpoint's journal into the one before it, then drop it.
	while (true)
	{
		const auto gone = pbd::replay_rewind::eviction_choice(rewind_points_of(playback), total, playback.rewind.budget);
		if (!gone)
			break;
		auto& kept = *playback.rewind.points[*gone - 1];
		auto& dropped = *playback.rewind.points[*gone];
		// Give an unfinished image a chance to shrink at the next capture; playback never waits for compression.
		if (being_packed(kept) || being_packed(dropped))
			break;
		if (!materialize(kept) || !materialize(dropped))
			break;
		auto& before = kept.anchor;
		try
		{
			before.journal.fold(dropped.anchor.journal);
		}
		catch (const std::bad_alloc&)
		{
			// Marked as a full journal: a restore that needs it refuses and tries a later checkpoint.
			before.journal.overflow = true;
			pbd_session_log.warning("Rewind checkpoint at boundary %u lost its journal: out of memory", before.index);
		}
		kept.bytes = anchor_bytes(before);
		playback.rewind.points.erase(playback.rewind.points.begin() + static_cast<std::ptrdiff_t>(*gone));
		playback.rewind.evictions++;
		total = kept_bytes(playback);
	}

	return total;
}
