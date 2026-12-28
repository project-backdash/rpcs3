#include "Emu/PBD/core/rollback/pbd_correction_records.h"

#include "Emu/PBD/core/util/pbd_json.h"

namespace pbd::correction_journal
{
	namespace
	{
		template <std::size_t N>
		std::string row_list(record_view& record, std::size_t count)
		{
			std::string rows = "[";
			for (std::size_t i = 0; i < count; ++i)
				append_row(rows, record.read<std::array<std::uint32_t, N>>());
			rows += ']';
			return rows;
		}
	} // namespace

	std::string window_line(const window_record& row)
	{
		std::string hooks = "[";
		for (const auto& hook : row.hooks)
			if (hook[0])
				append_row(hooks, hook);
		hooks += ']';

		return json::object_writer{}
		    .string("type", "correction_end")
		    .integer("boundary", row.boundary)
		    .integer("correction_wall_ns", row.wall_ns)
		    .boolean("replay_vblank", row.replay_vblank)
		    .integer("virtual_vblanks_granted", row.granted)
		    .integer("virtual_vblanks_posted", row.posted)
		    .integer("virtual_vblanks_pending", row.pending)
		    .boolean("replay_skip_draws", row.replay_skip_draws)
		    .integer("frames_skipped_total", row.skipped)
		    .boolean("withhold_exact", row.withhold_exact)
		    .integer("withhold_flagged_total", row.flagged)
		    .integer("withhold_estimated", row.estimated)
		    .integer("window_hook_ns", row.hook_ns)
		    .value("window_hook_by_pc", hooks)
		    .integer("flip_absorbed", row.absorbed)
		    .integer("flip_redelivered", row.redelivered)
		    .integer("flip_dropped", row.dropped)
		    .integer("flip_resets", row.resets)
		    .integer("audio_underruns_begin", row.underruns_begin)
		    .integer("audio_underruns", row.underruns)
		    .integer("audio_advances_begin", row.advances_begin)
		    .integer("audio_advances", row.advances)
		    .integer("audio_silence_begin", row.silence_begin)
		    .integer("audio_silence", row.silence)
		    .integer("cid", row.cid)
		    .integer("marker", row.marker)
		    .boolean("marker_hit", row.marker_hit)
		    .integer("marker_lag_frames", row.lag_frames)
		    .integer("marker_hit_replayed", row.hit_replayed)
		    .integer("marker_hit_after_us", row.hit_after_us)
		    .integer("rsx_ended_end", row.ended)
		    .integer("rsx_skipped_end", row.skipped_end)
		    .integer("rsx_parked_end", row.parked)
		    .integer("handshake_waits", row.waits)
		    .integer("handshake_passed", row.passed)
		    .integer("withheld_at_risk_total", row.at_risk)
		    .integer("expired_withheld_total", row.expired)
		    .integer("peer_dropped_foreign", row.foreign)
		    .integer("peer_endpoint_changes", row.endpoint_changes)
		    .line();
	}

	std::string arm_line(std::span<const std::uint32_t> pages)
	{
		std::string by_mb = "[";
		for (std::size_t i = 0; i < pages.size();)
		{
			const std::uint32_t mb = pages[i] >> 8;
			std::uint32_t count = 0;
			for (; i < pages.size() && (pages[i] >> 8) == mb; ++i)
				++count;
			append_row(by_mb, std::array{mb << 20, count});
		}
		by_mb += ']';
		return json::object_writer{}
		    .string("type", "fault_arm")
		    .integer("armed", pages.size())
		    .value("by_mb", by_mb)
		    .line();
	}

	std::string remap_line(const remap_record& row)
	{
		return json::object_writer{}
		    .string("type", "fault_remap")
		    .integer("tick", row.tick)
		    .integer("addr", row.address)
		    .integer("size", row.size)
		    .boolean("writable", row.writable)
		    .integer("armed", row.armed)
		    .line();
	}

	std::string restore_line(record_view record)
	{
		const auto row = record.read<restore_record>();
		const auto size = record.read<restore_lengths>();
		const auto reason = record.text(size.reason);
		const auto suspend = record.text(size.suspend);
		const auto busy = row_list<3>(record, size.busy);
		const auto spans = record.text(size.spans);
		const auto undo = row_list<4>(record, size.undo);
		const auto foreign = row_list<2>(record, size.foreign);
		return json::object_writer{}
		    .string("type", "correction")
		    .integer("correct_at", row.at)
		    .integer("depth", row.depth)
		    .integer("predict_raw", row.predicted)
		    .boolean("restored", !size.has_reason)
		    .value("reason", size.has_reason ? json::quoted(reason) : "null")
		    .boolean("locks_free", row.locks_free)
		    .integer("locks_wait_ns", row.locks_wait_ns)
		    .value("locks_busy", busy)
		    .boolean("locks_forced", row.locks_forced)
		    .integer("suspend_ns", row.suspend_ns)
		    .value("suspend_skipped", size.skipped ? json::quoted(suspend) : "null")
		    .integer("restored_bytes", row.written)
		    .boolean("readback_ok", row.readback_ok)
		    .integer("readback_differing_bytes", row.differing)
		    .integer("readback_differing_excluded_bytes", row.excluded)
		    .value("readback_spans", "[" + spans + "]")
		    .integer("restore_ns", row.restore_ns)
		    .integer("rewind_ns", row.rewind_ns)
		    .integer("readback_ns", row.readback_ns)
		    .integer("rearm_ns", row.rearm_ns)
		    .boolean("readback_checked", row.checked)
		    .integer("exclusion_file_ranges", row.exclusion_ranges)
		    .integer("undo_pages_applied", row.applied)
		    .integer("undo_pages_available", row.available)
		    .integer("undo_duplicates_omitted", row.duplicates)
		    .integer("undo_excluded_bytes", row.undo_excluded)
		    .integer("undo_saves_total", row.saves)
		    .integer("undo_overflows", row.overflows)
		    .value("undo_pages", undo)
		    .integer("published_before", row.published)
		    .integer("fault_captures", row.captures)
		    .integer("fault_foreign", row.foreign)
		    .integer("fault_foreign_pages", row.foreign_pages)
		    .integer("fault_shared", row.shared)
		    .integer("fault_armed_pages", row.armed)
		    .integer("fault_capture_ns", row.capture_ns)
		    .integer("fault_arm_ns", row.arm_ns)
		    .integer("fault_arm_calls", row.arm_calls)
		    .integer("fault_remaps", row.remaps)
		    .boolean("remapped_in_window", row.remapped)
		    .value("undo_foreign_pages", foreign)
		    .integer("cid", row.cid)
		    .integer("marker", row.marker)
		    .integer("rsx_ended", row.ended)
		    .integer("rsx_skipped", row.skipped)
		    .integer("rsx_parked", row.parked)
		    .integer("rsx_get", row.get)
		    .integer("rsx_put", row.put)
		    .line();
	}
} // namespace pbd::correction_journal
