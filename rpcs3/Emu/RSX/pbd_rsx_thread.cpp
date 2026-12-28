#include "stdafx.h"
#include "RSXThread.h"
#include "rsx_methods.h"

#include "Emu/Memory/vm.h"
#include "Emu/PBD/core/display/pbd_stage_blur.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Emu/PBD/core/session/pbd_requested_snapshot.h"
#include "Emu/PBD/emulator/display/pbd_present_identity.h"
#include "Emu/PBD/emulator/session/pbd_freeze_readers.h"
#include "Emu/PBD/emulator/session/pbd_upstream_counters.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/System.h"
#include "Emu/system_config.h"

#include <chrono>
#include <mutex>
#include <thread>

// The RSX thread's part of the PBD layer: which guest command each flip belongs to, which frames around a corrected window
// are withheld, and the state the freeze report reads. RSXThread.cpp calls these at the end of a frame.

namespace rsx
{
	// Walks guest FIFO words from EA `from` to EA `to`. Without `allow_methods` only NOPs (count 0 headers) and
	// JUMPs may lie between them: that is what a segment-switch callback leaves in front of the next command. With it,
	// complete method packets and one level of CALL ... RETURN are walked too (the title's flip sequence CALLs a static
	// routine at IO offset 0), but no packet may touch the flip methods FLIP_HEAD..DRIVER_QUEUE (another flip) and a
	// called routine may not nest flow control. Returns the number of words walked from `from`, or -1 when `to` is not
	// reached within the bound; stop_pos/stop_word name the rejected word.
	int thread::pbd_fifo_chain(u32 from, u32 to, bool allow_methods, u32* stop_pos, u32* stop_word) const
	{
		constexpr u32 flip_first = GCM_FLIP_HEAD << 2, flip_last = ((GCM_DRIVER_QUEUE + 8) << 2) - 4;
		// A packet writes methods [m, m + 4 * (n - 1)] unless it is non-incrementing (only m).
		const auto touches_flip = [&](u32 word, u32 n)
		{
			const u32 m = word & 0xfffc;
			const u32 last = (word & RSX_METHOD_NON_INCREMENT_CMD_MASK) == RSX_METHOD_NON_INCREMENT_CMD ? m : m + 4 * (n - 1);
			return n && m <= flip_last && last >= flip_first;
		};
		u32 pos = from;
		int words = 0;
		const auto stop = [&](u32 at, u32 word)
		{
			if (stop_pos)
				*stop_pos = at;
			if (stop_word)
				*stop_word = word;
			return -1;
		};
		for (int step = 0; step < 256 && pos != umax; step++)
		{
			if (pos == to)
				return words;
			if (!vm::check_addr(pos, vm::page_readable, 4))
				return stop(pos, 0xffffffff);
			const u32 word = vm::read32(pos);
			if ((word & RSX_METHOD_OLD_JUMP_CMD_MASK) == RSX_METHOD_OLD_JUMP_CMD)
			{
				pos = iomap_table.get_addr(word & RSX_METHOD_OLD_JUMP_OFFSET_MASK);
				words++;
				continue;
			}
			if ((word & RSX_METHOD_NEW_JUMP_CMD_MASK) == RSX_METHOD_NEW_JUMP_CMD)
			{
				pos = iomap_table.get_addr(word & RSX_METHOD_NEW_JUMP_OFFSET_MASK);
				words++;
				continue;
			}
			if (allow_methods && (word & RSX_METHOD_CALL_CMD_MASK) == RSX_METHOD_CALL_CMD)
			{
				u32 sub = iomap_table.get_addr(word & RSX_METHOD_CALL_OFFSET_MASK);
				bool returned = false;
				for (u32 inner = 0; inner < 0x4000 && sub != umax; inner++)
				{
					if (!vm::check_addr(sub, vm::page_readable, 4))
						return stop(sub, 0xffffffff);
					const u32 op = vm::read32(sub);
					// As RSXFIFO.cpp: RETURN ends the single CALL layer, JUMPs are followed inside it, a nested CALL is an error.
					if ((op & RSX_METHOD_RETURN_MASK) == RSX_METHOD_RETURN_CMD)
					{
						returned = true;
						break;
					}
					if ((op & RSX_METHOD_OLD_JUMP_CMD_MASK) == RSX_METHOD_OLD_JUMP_CMD)
					{
						sub = iomap_table.get_addr(op & RSX_METHOD_OLD_JUMP_OFFSET_MASK);
						continue;
					}
					if ((op & RSX_METHOD_NEW_JUMP_CMD_MASK) == RSX_METHOD_NEW_JUMP_CMD)
					{
						sub = iomap_table.get_addr(op & RSX_METHOD_NEW_JUMP_OFFSET_MASK);
						continue;
					}
					if (op & RSX_METHOD_NON_METHOD_CMD_MASK)
						return stop(sub, op);
					const u32 n = (op >> 18) & 0x7ff;
					if (touches_flip(op, n))
						return stop(sub, op);
					sub += 4 * (n + 1);
				}
				if (!returned)
					return stop(pos, word);
				pos += 4;
				words++;
				continue;
			}
			if (word & RSX_METHOD_NON_METHOD_CMD_MASK)
				return stop(pos, word);
			const u32 count = (word >> 18) & 0x7ff;
			if (!count)
			{
				pos += 4;
				words++;
				continue;
			}
			if (!allow_methods || touches_flip(word, count))
				return stop(pos, word);
			pos += 4 * (count + 1);
			words += static_cast<int>(count + 1);
		}
		return pos == to ? words : stop(pos, 0);
	}

	pbd::frame_presentation::frame_tag_queue::record thread::pbd_pop_flip_token(u32 buffer, bool forced)
	{
		// The address of the DRIVER_QUEUE header being executed; none when this frame end is not that method (a forced or
		// unqueued flip), which pop_command reports as an explicit fault.
		u32 address = pbd::frame_presentation::frame_tag_queue::no_address;
		if (!forced && is_current_thread() && fifo_ctrl)
		{
			const u32 method = fifo_ctrl->last_cmd() & 0xfffc;
			const u32 pos = fifo_ctrl->pbd_cmd_pos();
			if (pos != umax && method >= (GCM_DRIVER_QUEUE << 2) && method < ((GCM_DRIVER_QUEUE + 8) << 2))
				address = iomap_table.get_addr(pos);
		}
		// The LLE leaves either nothing (the command is at the registered write pointer) or, when the segment is full
		// (write pointer + 0x10 > end), exactly one JUMP at the write pointer; the RSX must have executed that JUMP.
		const u32 jump_src = m_pbd_jump_src != umax ? iomap_table.get_addr(m_pbd_jump_src) : umax;
		const u32 jump_dst = m_pbd_jump_dst != umax ? iomap_table.get_addr(m_pbd_jump_dst) : umax;
		auto token = pbd::frame_presentation::frame_tags.pop_command(buffer, address,
			[&](const pbd::frame_presentation::frame_tag_queue::record& r, u32 to) -> int
			{
				if (to == r.entry_current)
					return 0;
				const bool segment_full = r.gcm_end != umax && r.entry_current + 0x10 > r.gcm_end;
				return segment_full && jump_src == r.entry_current && jump_dst == to ? 1 : -1;
			});
		if (address != pbd::frame_presentation::frame_tag_queue::no_address)
		{
			token.rsx_dq_seq = ++m_pbd_dq_seq;
			m_pbd_jump_src = m_pbd_jump_dst = ~0u;
		}
		return token;
	}

	void thread::pbd_note_flip_head(u32 arg)
	{
		// Only the RSX thread, executing the FLIP_HEAD method itself, records it (a PPU syscall 0x102 never does).
		if (!pbd::frame_presentation::queue_tags_enabled() || !is_current_thread() || !fifo_ctrl)
			return;
		m_pbd_flip_head_address = ~0u;
		m_pbd_flip_head_arg = arg;
		m_pbd_fh_dq_seq = m_pbd_dq_seq;
		const u32 method = fifo_ctrl->last_cmd() & 0xfffc;
		const u32 pos = fifo_ctrl->pbd_cmd_pos();
		if (pos != umax && method >= (GCM_FLIP_HEAD << 2) && method < ((GCM_FLIP_HEAD + 2) << 2))
			m_pbd_flip_head_address = iomap_table.get_addr(pos);
	}

	void thread::pbd_stage_blur_frame_end(context* ctx)
	{
		// Stage blur option: the stage and scene words, read only, and only while the option is on.
		pbd::stage_blur::frame_words words{};
		const bool enabled = g_cfg.video.pbd_remove_stage_blur.get() && pbd::supported_title::running();
		if (enabled)
		{
			const auto word = [](u32 address)
			{
				return vm::check_addr(address, vm::page_readable, 4) ? static_cast<u32>(vm::read32(address)) : ~0u;
			};
			words = {word(pbd::stage_blur::stage_address), word(pbd::supported_game::scene_address)};
		}
		ctx->core.stage_blur_frame_end(enabled, words);
	}

	void thread::pbd_count_withheld(context* ctx)
	{
		// This frame end is in-band (on_frame_end runs on the RSX thread): count the withheld frames down here.
		if (m_pbd_withhold_left && --m_pbd_withhold_left == 0)
		{
			ctx->frame_skip.skip_current_frame = false;
			m_pbd_replay_skip = false;
			m_pbd_black_probe.window_ended();
		}
		// A marker the FIFO never stood at (three frame ends) is dropped so that later ones are not stuck behind it.
		if (m_pbd_marker_read != pbd_pacing.marker_write.load(std::memory_order_acquire) && !m_pbd_withhold_left && ++m_pbd_marker_age >= 3)
		{
			// With PBD_REPLAY_WITHHOLD_AT_RISK=1: the three frames ended while this marker was pending were withheld at
			// risk; its restore re-executes `depth` ticks, so withhold the rest of them instead of showing re-executed frames once
			// the marker is dropped (forced skew at depth 8 would otherwise present frames 4-8 of the window).
			const u32 depth = static_cast<u32>(pbd_pacing.markers[m_pbd_marker_read % pbd_pacing.markers.size()].load(std::memory_order_acquire) >> 32);
			m_pbd_marker_read++;
			m_pbd_marker_age = 0;
			pbd_pacing.markers_missed.fetch_add(1, std::memory_order_relaxed);
			if (pbd_pacing.withhold_at_risk.load(std::memory_order_relaxed) && depth > 3)
			{
				m_pbd_withhold_left = depth - 3;
				ctx->frame_skip.skip_current_frame = true;
				m_pbd_replay_skip = true;
				pbd_pacing.markers_expired_withheld.fetch_add(depth - 3, std::memory_order_relaxed);
			}
		}
	}

	void thread::pbd_queue_frame(context* ctx, u32 buffer, bool forced)
	{
		const auto tag = pbd::frame_presentation::queue_tags_enabled() ?
		                     pbd_pop_flip_token(buffer, forced) :
		                     pbd::frame_presentation::frame_tag_queue::record{buffer};
		auto& queued_flip = m_display.queue_frame(ctx, buffer, tag);
		if (pbd::frame_presentation::queue_tags_enabled())
			pbd::frame_presentation::tag_trace::get().token_state("command_consumed", tag, 0,
				pbd::frame_presentation::command_state_name(tag.command));
		const bool exact = pbd_pacing.exact.load(std::memory_order_relaxed) != 0;
		queued_flip.skip_frame = ctx->frame_skip.skip_current_frame;
		// PBD_REPLAY_WITHHOLD_AT_RISK=1: a live frame ending while a started restore's marker is still ahead of the FIFO
		// read position was drawn (at least partly) after the restore rewrote guest memory: withhold its image (draws already ran).
		if (exact && !ctx->frame_skip.skip_current_frame && pbd_pacing.withhold_at_risk.load(std::memory_order_relaxed) &&
			pbd_pacing.restores_started.load(std::memory_order_acquire) != m_pbd_marker_read)
		{
			queued_flip.skip_frame = true;
			pbd_pacing.frames_withheld_at_risk.fetch_add(1, std::memory_order_relaxed);
		}
		if (exact && !ctx->frame_skip.skip_current_frame && !queued_flip.buffer_queue.empty())
		{
			const bool restore_ahead = m_pbd_marker_read != pbd_pacing.marker_write.load(std::memory_order_acquire) && !m_pbd_withhold_left;
			queued_flip.buffer_queue.back().pbd_probe = m_pbd_black_probe.live_frame(restore_ahead, m_pbd_marker_read + 1, m_pbd_marker_age);
		}
		if (m_pbd_replay_skip && ctx->frame_skip.skip_current_frame)
			pbd_pacing.frames_skipped.fetch_add(1, std::memory_order_relaxed);
		pbd_pacing.frames_ended.fetch_add(1, std::memory_order_acq_rel);
		if (exact)
			pbd_count_withheld(ctx);
		// Frames submitted while the session re-executes a corrected window are flipped without their
		// draw calls; the first frame after the window is drawn again. Independent of the frame-skip setting.
		else if (const bool replaying = pbd_pacing.skip_draws.load(std::memory_order_relaxed); replaying || m_pbd_replay_skip)
		{
			ctx->frame_skip.skip_current_frame = replaying;
			m_pbd_replay_skip = replaying;
		}
		if (pbd::frame_presentation::queue_tags_enabled())
			pbd::frame_presentation::tag_trace::get().consume(tag,
				m_display.get_flip_index() + pbd::frame_presentation::flip_base.load(std::memory_order_acquire), queued_flip.skip_frame,
				m_pbd_replay_skip, m_pbd_withhold_left, +ctrl->get, +ctrl->put);
	}

	void thread::pbd_publish_debug_state()
	{
		// Only the report of a session that ended or stands still reads it.
		if (!pbd::supported_title::running())
			return;
		pbd_diagnostic_snapshot snapshot;
		if (ctrl)
		{
			snapshot.get = ctrl->get.load();
			snapshot.put = ctrl->put.load();
			snapshot.ref = ctrl->ref.load();
		}
		snapshot.label = m_ctx ? m_ctx->fw.label_addr : 0;
		snapshot.flip_status = m_display.get_flip_status();
		snapshot.flip_index = static_cast<u32>(m_display.get_flip_index());
		snapshot.queued = m_display.queued_flip().in_progress;
		snapshot.queued_skip = m_display.queued_flip().skip_frame;
		snapshot.skip = m_ctx && m_ctx->frame_skip.skip_current_frame;
		snapshot.withhold_left = m_pbd_withhold_left;
		snapshot.marker_read = m_pbd_marker_read;
		snapshot.marker_age = m_pbd_marker_age;
		snapshot.replay_skip = m_pbd_replay_skip;
		std::lock_guard lock(m_pbd_diagnostic_mutex);
		m_pbd_diagnostic = snapshot;
	}

	void thread::cpu_work()
	{
		cpu_thread::cpu_work();
		m_pbd_freeze_snapshot->publish([this]() noexcept
			{
				return pbd::freeze_probe::capture_graphics(*this, m_display);
			});
	}

	std::string thread::pbd_freeze_state()
	{
		m_pbd_freeze_snapshot->take(); // Discard a late response to an earlier request.
		if (!m_pbd_freeze_snapshot->request())
			return "freeze_state unavailable: owner did not publish\n";
		add_remove_flags(cpu_flag::pending, {});
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(10);
		do
		{
			if (const auto value = m_pbd_freeze_snapshot->take())
				return pbd::freeze_probe::outside_graphics_text(*value);
			std::this_thread::yield();
		} while (std::chrono::steady_clock::now() < deadline);
		return "freeze_state unavailable: owner did not publish\n";
	}

	std::string thread::pbd_debug_state() const
	{
		pbd_diagnostic_snapshot snapshot;
		{
			std::unique_lock lock(m_pbd_diagnostic_mutex, std::try_to_lock);
			if (!lock)
				return "sampled RSX state unavailable: lock busy (diagnostic)";
			snapshot = m_pbd_diagnostic;
		}
		return pbd_flip_debug_state() +
		       fmt::format("; sampled ctrl get 0x%x put 0x%x ref 0x%x label_addr 0x%x; flip_status %u (0 = done under LLE libgcm always), int_flip_index %u, "
		                   "vblank_count %u, requested_vsync %d, async_flip_requested 0x%x, "
						   "queued_flip in_progress %d skip_frame %d, skip_current_frame %d, withhold_left %u, marker_read %u, marker_age %u, replay_skip %d",
				   snapshot.get, snapshot.put, snapshot.ref, snapshot.label, snapshot.flip_status, snapshot.flip_index, m_display.get_vblank_count(),
				   requested_vsync.load() ? 1 : 0,
				   (m_display.has_flip_request(flip_request::emu_requested) ? 1u : 0u) | (m_display.has_flip_request(flip_request::native_ui) ? 2u : 0u),
				   snapshot.queued ? 1 : 0, snapshot.queued_skip ? 1 : 0, snapshot.skip ? 1 : 0, snapshot.withhold_left, snapshot.marker_read,
				   snapshot.marker_age, snapshot.replay_skip ? 1 : 0);
	}

	void thread::pbd_verify_flip_token(display_flip_info_t& info, u32 buffer)
	{
		if (pbd::frame_presentation::queue_tags_enabled())
		{
			// The FLIP_HEAD that requested this flip must follow the token's own DRIVER_QUEUE command in the
			// same flip sequence (only complete non-flip methods, NOPs or JUMPs in between) and name the same buffer.
			using pbd::frame_presentation::command_state;
			auto& token = info.pbd_token;
			const u32 head = std::exchange(m_pbd_flip_head_address, ~0u);
			const bool bound = token.command == command_state::exact || token.command == command_state::via_chain;
			token.flip_head_address = head;
			u32 stop_pos = umax, stop_word = umax;
			// The chain starts after the DRIVER_QUEUE packet (header + its argument count), and the flip's resolved buffer
			// (sys_rsx 0x102 index, possibly "last queued") must be the token's.
			const u32 dq_header = bound && token.fifo_address != umax && vm::check_addr(token.fifo_address, vm::page_readable, 4) ?
			                          +vm::read32(token.fifo_address) :
			                          0u;
			const u32 dq_bytes = 4 * (((dq_header >> 18) & 0x7ff) + 1);
			// Consumed stream: no other DRIVER_QUEUE executed between this token's and this FLIP_HEAD; the memory walk corroborates.
			token.flip_head_verified = bound && head != umax && dq_header && buffer == token.buffer &&
			                           token.rsx_dq_seq && token.rsx_dq_seq == m_pbd_fh_dq_seq &&
			                           pbd_fifo_chain(token.fifo_address + dq_bytes, head, true, &stop_pos, &stop_word) >= 0;
			if (bound && !token.flip_head_verified)
				pbd::frame_presentation::frame_tags.fault();
			// What follows describes the flip for the frame-tag trace alone.
			if (!pbd::frame_presentation::tag_trace::get().active())
				return;
			std::string disposition = token.flip_head_verified ? std::string("flip_head_chained") :
			                          head == umax             ? std::string("no_flip_head") :
			                                         fmt::format("flip_head_unchained arg 0x%x buffer %u stop 0x%08x (+0x%x) word 0x%08x", m_pbd_flip_head_arg,
														 buffer, stop_pos, stop_pos == umax ? umax : stop_pos - token.fifo_address, stop_word);
			// Diagnostic: the words between the two commands for the first failures only.
			static u32 s_pbd_dumps = 0;
			if (!token.flip_head_verified && head != umax && token.fifo_address != umax && head > token.fifo_address &&
				head - token.fifo_address <= 0x100 && s_pbd_dumps++ < 4)
			{
				disposition += " words";
				for (u32 at = token.fifo_address; at <= head; at += 4)
					fmt::append(disposition, " %08x", vm::check_addr(at, vm::page_readable, 4) ? +vm::read32(at) : 0xdeadbeefu);
				const u32 call0 = iomap_table.get_addr(0);
				fmt::append(disposition, " io0_ea %08x sub", call0);
				for (u32 i = 0; i < 24 && call0 != umax; i++)
					fmt::append(disposition, " %08x", vm::check_addr(call0 + i * 4, vm::page_readable, 4) ? +vm::read32(call0 + i * 4) : 0xdeadbeefu);
			}
			pbd::frame_presentation::tag_trace::get().token_state("flip_executed", token,
				m_display.get_flip_index() + pbd::frame_presentation::flip_base.load(std::memory_order_acquire), disposition.c_str());
		}
	}
} // namespace rsx
