#include "stdafx.h"
#include "VKGSRender.h"
#include "pbd_surface.h"
#include "vkutils/image_helpers.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/session/pbd_fight_timing.h"
#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"
#include "Emu/PBD/emulator/display/pbd_present_identity.h"
#include "Emu/PBD/emulator/display/pbd_present_pacing.h"
#include "Emu/Cell/timers.hpp"
#include "Emu/System.h"
#include "util/video_provider.h"

#include <thread>

#ifdef _WIN32
#include "Emu/PBD/platform/windows/pbd_present_window.h"
#endif

// The renderer's part of the PBD layer: what it reads back from presented frames, how it keeps a swapchain through the game
// host's window changes, and when a frame leaves and is noted. VKPresent.cpp calls these at the points of a flip they
// belong to.

// The storage for reading a frame of the clip back, or nullptr when the frame has to be dropped. It is made before the
// capture's first command, so a refusal leaves the flip as it was.
pbd::clip_readback* VKGSRender::clips_prepare(VkFormat format, u32 width, u32 height)
{
	if (!m_current_frame || !width || !height || width > 8192 || height > 8192)
		return nullptr;
	const auto order = pbd::pixel_order_of(format);
	if (order == pbd::pixel_order::unknown || static_cast<usz>(m_current_frame - m_frame_context_storage.data()) >= m_frame_context_storage.size())
		return nullptr;
	// Two spares beyond the frame contexts cover the copies the copy thread has not finished.
	auto* slot = m_clip_readbacks.prepare(m_frame_context_storage.size() + 2, width, height, [&](pbd::clip_readback& item)
		{
			const u64 size = u64{width} * height * 4;
			if (!item.pixels.create(*m_device, size))
				return false;
			item.mapped = item.pixels.map(size);
			return item.mapped != nullptr;
		});
	if (slot)
		slot->bgra = order == pbd::pixel_order::bgra;
	return slot;
}

// `left` is the first column read.
void VKGSRender::clips_record(pbd::clip_readback& slot, vk::image& image, u32 left)
{
	slot.time_us = get_system_time();
	slot.pixels.copy_area(*m_current_command_buffer, image, left, slot.width, slot.height);
	slot.frame = m_current_frame;
	slot.pending = true;
}

void VKGSRender::clips_resolve(vk::frame_context_t* ctx)
{
	const auto deliver = [this](std::vector<u8>&& pixels, unsigned pitch, unsigned width, unsigned height, bool bgra, u64 time)
	{
		m_frame->present_frame_timed(std::move(pixels), pitch, width, height, bgra, time);
	};
	const auto lost = []
	{
		g_fxo->get<utils::video_provider>().frame_dropped();
	};
	// check_present_status cleans up every frame that finished since the last check, oldest first, so several
	// readbacks can be offered here back to back; the copy queue keeps them all and a refusal is counted.
	for (auto& item : m_clip_readbacks)
	{
		if (!item || !item->pending || item->frame != ctx)
			continue;
		auto& slot = *item;
		slot.pending = false;
		m_clip_copies.offer(slot.mapped, slot.width * 4, slot.width, slot.height, slot.bgra, slot.time_us, slot.copying, deliver, lost);
	}
}

// Copy before overlays and read only after the ordinary frame fence completes, without a queue flush or device wait.
void VKGSRender::pbd_photo_record(vk::image* image, u32 width, u32 height, u64 ticket, u64 generation, u64 flip)
{
	if (!m_current_frame || m_frame_context_storage.empty() || !image || !width || !height || width > 4096 || height > 4096 ||
		(image->format() != VK_FORMAT_B8G8R8A8_UNORM && image->format() != VK_FORMAT_R8G8B8A8_UNORM))
	{
		pbd::custom_photo::pending.deliver(ticket, generation, flip, {}, 0, 0, false, false);
		return;
	}
	auto* slot = m_pbd_photo_slots.record(m_frame_context_storage, m_current_frame);
	if (!slot || slot->ticket)
		return;
	if (!slot->pixels.create(*m_device, u64{width} * height * 4))
	{
		pbd::custom_photo::pending.deliver(ticket, generation, flip, {}, 0, 0, false, false);
		return;
	}
	slot->ticket = ticket;
	slot->generation = generation;
	slot->flip = flip;
	slot->width = width;
	slot->height = height;
	slot->bgra = image->format() == VK_FORMAT_B8G8R8A8_UNORM;
	slot->pixels.copy_area(*m_current_command_buffer, *image, 0, width, height);
}

void VKGSRender::pbd_photo_resolve(vk::frame_context_t* ctx)
{
	auto* slot = m_pbd_photo_slots.completed(m_frame_context_storage, ctx);
	if (!slot || !slot->ticket || !slot->pixels)
		return;
	const u64 size = u64{slot->width} * slot->height * 4;
	const auto* bytes = slot->pixels.map(size);
	pbd::custom_photo::pending.deliver(slot->ticket, slot->generation, slot->flip,
		bytes ? std::span<const u8>(bytes, size) : std::span<const u8>{}, slot->width, slot->height, slot->bgra, bytes != nullptr);
	if (bytes)
		slot->pixels.unmap();
	slot->ticket = 0;
	slot->pixels.release();
}

void VKGSRender::pbd_screen_check_record(VkImage target, VkImageLayout& layout, const VkImageSubresourceRange& range)
{
	const auto images = pbd::surface::render_size<sizeu>(*m_swapchain);
	const u32 drawn_width = images.width, drawn_height = images.height;
	if (!m_swapchain->readable() || !drawn_width || !drawn_height)
		return;
	// A surface format this check cannot read leaves the request unanswered; the screen is then judged without the frame.
	const auto order = pbd::pixel_order_of(m_swapchain->get_surface_format());
	if (order == pbd::pixel_order::unknown)
		return;
	auto* recorded = m_pbd_screen_slots.record(m_frame_context_storage, m_current_frame);
	if (!recorded)
		return;
	auto& slot = *recorded;
	auto& frames = pbd::screen_check::frames();
	const auto request = frames.claim();
	if (!request)
		return;
	if (!slot.pixels && !slot.pixels.create(*m_device, pbd::screen_check::points * 4))
		return;
	slot.colours = {};
	slot.colours.width = drawn_width;
	slot.colours.height = drawn_height;
	slot.colours.image_width = images.width;
	slot.colours.image_height = images.height;
	slot.colours.request = request;
	slot.bgra = order == pbd::pixel_order::bgra;
	// The same places the game host reads from the window's client area (pbd::screen_check::point_x/point_y).
	std::array<VkOffset2D, pbd::screen_check::points> points{};
	for (u32 i = 0; i < pbd::screen_check::points; ++i)
		points[i] = {static_cast<s32>(pbd::screen_check::point_x(i, drawn_width)),
			static_cast<s32>(pbd::screen_check::point_y(i, drawn_height))};
	// The presented image's own layout follows; the caller moves it from here to the present layout.
	vk::change_image_layout(*m_current_command_buffer, target, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, range);
	layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	slot.pixels.copy_points(*m_current_command_buffer, target, points);
	slot.pending = true;
}

void VKGSRender::pbd_screen_check_resolve(vk::frame_context_t* ctx)
{
	auto* recorded = m_pbd_screen_slots.completed(m_frame_context_storage, ctx);
	if (!recorded || !recorded->pending)
		return;
	auto& slot = *recorded;
	slot.pending = false;
	const auto* px = slot.pixels.map(pbd::screen_check::points * 4);
	if (!px)
		return;
	auto colours = slot.colours;
	for (u32 i = 0; i < pbd::screen_check::points; ++i)
	{
		const u8* p = px + i * 4;
		const u32 r = slot.bgra ? p[2] : p[0], g = p[1], b = slot.bgra ? p[0] : p[2];
		colours.rgb[i] = (r << 16) | (g << 8) | b;
	}
	slot.pixels.unmap();
	pbd::screen_check::frames().answer(colours);
}

void VKGSRender::pbd_read_back(vk::frame_context_t* ctx)
{
#ifdef PBD_DIAGNOSTIC_BUILD
	pbd_black_probe_resolve(ctx);
#endif
	pbd_photo_resolve(ctx);
	pbd_screen_check_resolve(ctx);
	clips_resolve(ctx);
}

void VKGSRender::pbd_drop_readbacks()
{
	for (auto& slot : m_clip_readbacks)
		if (slot && std::exchange(slot->pending, false))
			g_fxo->get<utils::video_provider>().frame_dropped();
	for (auto& slot : m_pbd_screen_slots)
		slot.pending = false;
}

uptr VKGSRender::pbd_window_monitor() const
{
#ifdef _WIN32
	return pbd::present_window::monitor(m_frame->handle());
#else
	return 0;
#endif
}

void VKGSRender::pbd_suboptimal()
{
	// A report while the window's size or monitor differs from the swapchain's is real and always followed: the size poll in
	// flip() runs only on drivers without automatic window reports, and none watches the monitor.
	const bool follow = m_pbd_rebuilds.suboptimal();
	const bool window_changed = m_swapchain_dims.width != m_frame->client_width() + 0u ||
	                            m_swapchain_dims.height != m_frame->client_height() + 0u || m_pbd_monitor != pbd_window_monitor();
	if (follow || window_changed)
		should_reinitialize_swapchain = true;
	else if (m_pbd_rebuilds.report_held())
		rsx_log.warning("PBD present: the driver calls every new swapchain suboptimal at %ux%u; kept until the window changes.",
			m_swapchain_dims.width, m_swapchain_dims.height);
}

// Ends a frame that has no window to show it, as while the game is minimized. It takes its turn in the frame queue like a
// shown one: waiting here for the graphics card to finish it would slow the game down until the window comes back.
void VKGSRender::pbd_queue_unshown_frame()
{
	ensure(!m_current_frame->swap_command_buffer);
	m_current_frame->swap_command_buffer = m_current_command_buffer;
	close_and_submit_command_buffer();
	m_current_frame->swap_command_buffer->flush();

	m_current_command_buffer = m_primary_cb_list.next();
	m_current_command_buffer->reset();
	m_current_command_buffer->begin();

	advance_queued_frames();
}

void VKGSRender::pbd_log_status(const char* call, VkResult status)
{
	// The numbers as the driver returns them: 1000001003 suboptimal, -1000001004 out of date, -1000000000 surface lost.
	if (pbd::swapchain_rebuild::log_status(++m_pbd_status_count))
		rsx_log.notice("PBD present: %s returned %d on swapchain %u (%u results other than success so far)", call,
			static_cast<s32>(status), m_pbd_swapchain_number, m_pbd_status_count);
}

void VKGSRender::pbd_log_window(std::string_view made_for)
{
	// The swapchain takes the surface's current extent, which is the window's client size in physical pixels only when the
	// window and the thread reading its size are both DPI aware; a mismatch shows here as images unlike the client size.
	// Called on the thread that made the swapchain, so the thread awareness is the one its sizes were read with.
	// The renderer goes on without the line when there is no memory for it.
	pbd::try_optional([&]
		{
			std::string window = fmt::format("shown %s", m_frame->shown() ? "yes" : "no");
#ifdef _WIN32
			window += ", " + pbd::present_window::describe(m_frame->handle());
#endif
			const auto images = m_swapchain->get_image_extent();
			rsx_log.notice("PBD present: swapchain %u (%s); window client %ux%u, images %ux%u, %s", m_pbd_swapchain_number, made_for,
				m_swapchain_dims.width, m_swapchain_dims.height, images.width, images.height, window);
		});
}

std::string VKGSRender::pbd_note_rebuild(const sizeu& previous, uptr monitor)
{
	// A rebuild that only a suboptimal report asked for, for the size and monitor the replaced swapchain was made for,
	// counts toward keeping the swapchain (Emu/PBD/core/display/pbd_swapchain_rebuild.h).
	const bool same_size = previous.width == m_swapchain_dims.width && previous.height == m_swapchain_dims.height;
	const bool same_monitor = monitor == m_pbd_monitor;
	m_pbd_rebuilds.rebuilding(should_reinitialize_swapchain && !swapchain_unavailable, same_size && same_monitor);
	std::string reason;
	const auto because = [&reason](std::string_view part)
	{
		reason += reason.empty() ? "" : ", ";
		reason += part;
	};
	if (!same_size)
		because(fmt::format("window %ux%u -> %ux%u", previous.width, previous.height, m_swapchain_dims.width, m_swapchain_dims.height));
	if (!same_monitor)
		because("monitor changed");
	if (m_vsync_mode != g_cfg.video.vsync)
		because("vsync setting changed");
	if (m_pbd_surface_lost)
		because("surface lost");
	if (should_reinitialize_swapchain)
		because(same_size && same_monitor ? fmt::format("suboptimal, %u for this window", m_pbd_rebuilds.same_window_rebuilds()) : "suboptimal");
	if (reason.empty())
		because(swapchain_unavailable ? "unavailable" : "a request");
	return reason;
}

void VKGSRender::pbd_make_frame_contexts()
{
	// One at least, as at startup: a swapchain that was not made may have no images, and the draws and the unshown frames
	// still need a context.
	m_max_async_frames = std::max(m_swapchain->get_swap_image_count(), 1u);
	m_frame_context_storage.resize(m_max_async_frames);
	for (auto& ctx : m_frame_context_storage)
	{
		ctx.init(*m_device);
	}
	m_current_queue_index = 0;
	m_current_frame = &m_frame_context_storage[0];
}

bool VKGSRender::pbd_rebuild_swapchain()
{
	// Called both at the start of a flip and after a lost surface. A window with no size keeps its frame contexts.
	const auto attempt = [this]()
	{
		auto* wsi = dynamic_cast<vk::swapchain_WSI*>(m_swapchain.get());
		bool pending = false;
		if (wsi && !m_pbd_surface_lost && !wsi->is_headless())
		{
			const auto width = static_cast<u32>(m_frame->client_width()), height = static_cast<u32>(m_frame->client_height());
			if (width && height)
			{
				if (const auto capabilities = wsi->init_surface_capabilities())
				{
					const auto& surface = capabilities->first;
					pending = pbd::swapchain_rebuild::extent_pending(width, height, surface.maxImageExtent.width, surface.maxImageExtent.height,
						surface.currentExtent.width, surface.currentExtent.height);
				}
				else
					m_pbd_surface_lost = true;
			}
			if (pending || m_pbd_surface_lost)
				swapchain_unavailable = true;
		}
		return pbd::swapchain_rebuild::rebuild_for_extent(pending, m_current_frame != nullptr, [this]
			{
				return reinitialize_swapchain();
			});
	};
	const auto stopped = [this]()
	{
		// A device lost during a try is replaced with its renderer, by the core.
		return Emu.IsStopped() || m_device->is_lost();
	};
	return pbd::swapchain_rebuild::rebuild_for_flip(attempt, stopped, [this]
		{
			swapchain_unavailable = true;
			if (!m_current_frame)
				pbd_make_frame_contexts();
		});
}

// A frame early flush handed over waits for its slot on the game's rhythm (pbd_present_pacing.h); every 600 such frames
// the renderer reports where their time went (microseconds) and how evenly they left.
void VKGSRender::pbd_hold_present()
{
	const auto& p = m_pbd_present_stats;
	const u64 paced = p.paced;
	pbd::present_pacing::hold(m_pbd_present_rhythm, m_pbd_present_stats);
	if (p.paced != paced && p.paced % 600 == 0)
	{
		const s32 period = static_cast<s32>(pbd::present_pacing::period_us.load());
		rsx_log.notice("PBD present pacing: %u frames, %u late, mean hold %u; flip written after vblank p10/50/90 %d/%d/%d; "
					   "to renderer p50/90 %d/%d; shown every p10/50/90 %d/%d/%d, %u of %u within 1 ms of %d",
			p.paced, p.late, p.held_us / p.paced, p.after_vblank.percentile(10), p.after_vblank.percentile(50),
			p.after_vblank.percentile(90), p.to_renderer.percentile(50), p.to_renderer.percentile(90),
			p.intervals.percentile(10), p.intervals.percentile(50), p.intervals.percentile(90),
			p.intervals.within(period - 1'000, period + 1'000), p.intervals.count(), period);
	}
}

void VKGSRender::pbd_note_presented(const rsx::display_flip_info_t& info, const vk::image* image, u64 flip, u32 width, u32 height, u32 pitch, bool queued)
{
	const bool accepted = image && !swapchain_unavailable;
	if (pbd::held_presentation::output().play_image(info.pbd_token, static_cast<u64>(Emu.GetEmulationIdentifier()), accepted))
		pbd::stall_metrics::point("match_vs_image_ready", info.pbd_token.boundary, info.pbd_token.session_epoch, info.pbd_token.scene);
	if (pbd::fight_timing::requested())
	{
		const auto& token = info.pbd_token;
		const bool proved = token.verified();
		const u64 now = pbd::steady_ns();
		pbd::fight_timing::samples.delivered(token.session_epoch, token.boundary, now, token.live,
			proved, accepted && m_frame->shown());
		// Carry the command's proved boundary, never the PPU's newer temporal label. Joining the scene of the load before the
		// VS screen or before the battle in tick-boundary identifies the first VS image accepted for presentation; this is
		// not a monitor scan-out timestamp.
		if (token.live && proved && accepted && m_frame->shown())
			pbd::stall_metrics::point("image_present_accepted", token.boundary, token.session_epoch, token.token_segment);
		else if (accepted)
		{
			const u64 state = (m_frame->shown() ? 1ull : 0ull) | (token.live ? 2ull : 0ull) | (proved ? 4ull : 0ull) |
			                  (static_cast<u64>(token.command) << 8) | (token.accepted ? 0x10000ull : 0ull) | (token.flip_head_verified ? 0x20000ull : 0ull);
			pbd::stall_metrics::point("image_present_unavailable", token.boundary, token.caller_thread, state);
		}
	}
	if (accepted)
		pbd::held_presentation::output().picture(m_frame->shown());
	if (pbd::frame_presentation::queue_tags_enabled())
		pbd::frame_presentation::tag_trace::get().token_state("present_result", info.pbd_token, flip,
			pbd::swapchain_rebuild::present_disposition(queued, image != nullptr), width, height, pitch,
			width * 4, image ? static_cast<u32>(image->format()) : 0u);
}
