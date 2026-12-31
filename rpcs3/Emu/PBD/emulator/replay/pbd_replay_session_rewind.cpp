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
	// The compression worker still holds what this checkpoint is made of.
	bool being_packed(const pbd::session_runtime::rewind_point& point)
	{
		return point.sealed && !point.sealed->ready.load(std::memory_order_acquire);
	}

	std::vector<pbd::replay_rewind::point> rewind_points_of(const pbd::session_runtime::replay_playback& playback)
	{
		return pbd::replay_rewind::plan_list<pbd::replay_rewind::point>([&](auto& out)
			{
				out.reserve(playback.rewind.points.size());
				for (const auto& p : playback.rewind.points)
					out.push_back({p->anchor.index, p->anchor.match, p->anchor.frame, p->round, p->pinned, p->bytes, being_packed(*p)});
			});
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
		file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "rewind_capture_refused")
			        .integer("boundary", index)
			        .string("reason", reason)
			        .line();
			});
	}

	void write_rewind_point(auto& file, u32 index, const pbd::session_runtime::rewind_point& newest, usz points, u64 total, u32 evictions)
	{
		file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "rewind_point")
			        .integer("boundary", index)
			        .integer("frame", newest.anchor.frame)
			        .integer("round", newest.round)
			        .boolean("pinned", newest.pinned)
			        .integer("points", points)
			        .integer("mib", total >> 20)
			        .integer("evictions", evictions)
			        .line();
			});
	}

	void write_rewind_restore(auto& file, u32 to, u32 frame, u32 from, u32 asked_frame, u32 asked_round, usz points, usz tries)
	{
		file.write_row([&]
			{
				return pbd::json::object_writer{}
			        .string("type", "rewind_restore")
			        .integer("to", to)
			        .integer("frame", frame)
			        .integer("from", from)
			        .integer("asked_frame", asked_frame)
			        .integer("asked_round", asked_round)
			        .integer("points", points)
			        .integer("tries", tries)
			        .line();
			});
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
	const auto choice = pbd::replay_rewind::restore_choice(points, match_number, frame, exact, round);
	if (!choice)
		return false;
	for (usz k = *choice, tries = 0; k < playback.rewind.points.size() && tries < 8; k++, tries++)
	{
		auto& target = playback.rewind.points[k]->anchor;
		if (target.index >= from || (exact && target.frame > pbd::replay_rewind::last_checkpoint_frame(frame)))
			break;
		// A later round is no answer to a round the viewer chose.
		if (round && playback.rewind.points[k]->round > round)
			break;
		bool decoded = true;
		const auto journals = pbd::replay_rewind::plan_list<takeover_anchor*>([&](auto& list)
			{
				pbd::replay_rewind::journal_coverage coverage;
				for (usz j = k; j < playback.rewind.points.size(); j++)
				{
					auto& point = *playback.rewind.points[j];
					const bool needed = coverage.include(point.anchor.journal.pages);
					if (j != k && !needed && !point.anchor.journal.overflow)
						continue;
					if (!materialize(point, j == k))
					{
						decoded = false;
						return;
					}
					list.push_back(&point.anchor);
				}
			});
		if (!decoded || journals.empty() || !resume_journal(*playback.rewind.points[k]))
		{
			// Preparation touched no guest memory. A damaged earlier image need not cost the round's own pin.
			if (round && target.frame < frame && pbd::replay_rewind::round_choice(points, match_number, round))
				continue;
			playback.takeover.refusal = decoded ? pbd::replay_takeover::refusal::anchor_allocation_failed :
			                                      pbd::replay_takeover::refusal::checkpoint_decode_failed;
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
		playback.takeover.keyframe.checkpoint.valid = false;
		write_rewind_restore(playback.replay.control_file, target.index, target.frame, from, frame, round,
			playback.rewind.points.size(), tries + 1);
		return true;
	}
	return false;
}

// Run the recorded inputs at the fast vblank rate with the sound off until the requested frame or round.
void pbd::session_runtime::replay_steps::begin_fast_to(u32 match_number, u32 frame, u32 round)
{
	set_pause(false);
	set_speed(0);
	// Replace the entire target, even when switching from a round jump to a frame seek.
	auto& fast = playback.replay.fast;
	fast = {.rate = fast.rate, .to_match = match_number, .to_frame = frame, .to_round = round};
	start_replay_fast(engine.pacing, playback);
}

// A round's pinned checkpoint may have been evicted. Run the missing inputs from the earlier one that was kept.
void pbd::session_runtime::replay_steps::seek_after_restore(u32 frame, bool paused_after)
{
	const auto& landed = playback.rewind.points.back()->anchor;
	if (frame > landed.frame)
		begin_fast_to(landed.match, frame);
	else
		drop_replay_fast(playback);
	playback.rewind.seek(landed.match, std::max(frame, landed.frame), paused_after);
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
		if (!rewind_restore(match_number, frame, 0, index, exact))
		{
			if (engine.session.pending_end == guard_failed)
				return;
			log_event("seek_refused", static_cast<s32>(frame));
			rsx::overlays::queue_message(std::string("That moment cannot be restored. Try a later point or reopen the replay."), 3'000'000);
			return;
		}
		playback.replay.pad_prev = held;
		playback.replay.viewer.previous = held;
		playback.replay.viewer.release_required = false;
		playback.replay.viewer.seek_repeat = repeat;
		playback.takeover.ignore_pad_until_release = false;
		seek_after_restore(frame, paused_after);
	}
	else
	{
		begin_fast_to(match_number, frame);
		playback.rewind.seek(match_number, frame, paused_after);
	}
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

// Rebuild the round from recorded inputs. Going back must leave its first fight input for the viewer
// where possible, including when the recording has no complete round initializer.
void pbd::session_runtime::replay_steps::go_to_round(u32 round)
{
	if (!engine.session.in_match || !round || playback.takeover.phase != pbd::replay_takeover::phase::watching || playback.replay.control_port)
		return;
	const u32 match_number = engine.session.matches;
	const auto* row = pbd::replay_viewer::find_round(playback.replay.viewer_rounds, match_number, round);
	// A previously watched fight can have an observed start even when its native initializer was missed.
	// A scripted jump can also run before the viewer has listed the recording's round starts.
	const auto fight = row ? std::optional{row->fight} : engine.direct_match.round_frame(round);
	if (!fight && engine.direct_match.enabled())
	{
		log_event("round_refused", static_cast<s32>(round));
		rsx::overlays::queue_message(std::string("This replay has no recorded start for that round."), 3'000'000);
		return;
	}
	const bool paused_after = playback.rewind.seeking ? playback.rewind.pause_after : playback.replay.paused;
	if (round > playback.replay.round)
	{
		if (playback.replay.fast.active)
			return;
		begin_fast_to(match_number, 0, round);
		playback.rewind.seek(match_number, pbd::session_runtime::match_frame(engine, index), paused_after);
		log_event("round", static_cast<s32>(round));
		return;
	}
	const u32 frame = fight.value_or(0);
	const u16 held = playback.replay.pad_prev;
	if (!rewind_restore(match_number, frame, round, index))
	{
		if (engine.session.pending_end == guard_failed)
			return;
		log_event("round_refused", static_cast<s32>(round));
		rsx::overlays::queue_message(std::string("That round cannot be restored here. Keep watching or reopen the replay."), 3'000'000);
		return;
	}
	playback.replay.pad_prev = held;
	playback.replay.viewer.barrier(held);
	seek_after_restore(frame, paused_after);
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

// Exit works throughout fast forward, including a launch straight to a saved moment. Only a running seek also
// reads Left / Right to move its target. Return true when a restore must leave this dispatch.
bool pbd::session_runtime::replay_steps::fast_controls()
{
	using namespace pbd::replay_viewer;
	const auto pointer = pointer_ui.take(page::none, pbd::replay_takeover::phase::watching, engine.session.matches);
	if (engine.session.pending_end != collecting)
		return false;
	if (pointer == pointer_exit)
	{
		engine.session.pending_end = user_stopped;
		log_event("exit_menu", 0);
		return false;
	}
	if (pointer == pointer_picture)
		pbd::watch_view::show_all();
	const auto input = read_controls();
	const u16 pad = input.word;
	// The release barrier on arrival uses this same sample of both pads and the keyboard,
	// including when the fast forward began at launch.
	playback.replay.pad_prev = pad;
	playback.replay.viewer.hud_previous = input.hud;
	// Select alone brings up no leave prompt while the picture runs fast. Settings owns both pads while open.
	constexpr u16 chord = pad_bits::select | pad_bits::start;
	std::array devices{input.pads[0], input.pads[1], input.keys};
	for (auto& device : devices)
		device = (device & chord) == chord ? device : u16{0};
	if (leave_held(devices) || !playback.rewind.seeking)
		return false;
	const u16 pressed = static_cast<u16>(pad & ~playback.replay.viewer.previous);
	playback.replay.pad = 0;
	playback.replay.viewer.previous = pad;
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
		const bool unpacked = kept.sealed != nullptr;
		if (!materialize(kept) || !materialize(dropped, false))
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
		// The expanded survivor can be larger than the pair. Let the next capture repack it before thinning again.
		if (unpacked)
			break;
	}

	return total;
}
