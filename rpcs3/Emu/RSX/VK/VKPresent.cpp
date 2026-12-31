// Modified by Project Backdash, 2026-12-10 to 2026-12-30.
#include "stdafx.h"
#include "VKCommandStream.h"
#include "VKGSRender.h"
#include "pbd_surface.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/PBD/emulator/display/pbd_present_identity.h"
#ifdef PBD_DIAGNOSTIC_BUILD
#include "Emu/PBD/emulator/diagnostics/pbd_exact_frame_capture.h"
#endif
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"
#include "vkutils/buffer_object.h"
#include "vkutils/memory.h"
#include "Emu/RSX/Overlays/overlay_manager.h"
#include "Emu/RSX/Overlays/overlay_debug_overlay.h"
#include "Emu/Cell/Modules/cellVideoOut.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/session/pbd_fight_timing.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"

#include "upscalers/bilinear_pass.hpp"
#include "upscalers/fsr_pass.h"
#include "upscalers/nearest_pass.hpp"
#include "util/asm.hpp"
#include "util/video_provider.h"
#include "util/pbd_frame_copy.h"
#include "Emu/Cell/timers.hpp"

#include "Emu/RSX/NV47/HW/context_accessors.define.h"

LOG_CHANNEL(screenshot_log, "SCREENSHOT");

extern atomic_t<bool> g_user_asked_for_screenshot;
extern atomic_t<recording_mode> g_recording_mode;

namespace
{
	VkFormat RSX_display_format_to_vk_format(u8 format)
	{
		switch (format)
		{
		default:
			rsx_log.error("Unhandled video output format 0x%x", static_cast<s32>(format));
			[[fallthrough]];
		case CELL_VIDEO_OUT_BUFFER_COLOR_FORMAT_X8R8G8B8:
			return VK_FORMAT_B8G8R8A8_UNORM;
		case CELL_VIDEO_OUT_BUFFER_COLOR_FORMAT_X8B8G8R8:
			return VK_FORMAT_R8G8B8A8_UNORM;
		case CELL_VIDEO_OUT_BUFFER_COLOR_FORMAT_R16G16B16X16_FLOAT:
			return VK_FORMAT_R16G16B16A16_SFLOAT;
		}
	}
}

pbd::swapchain_rebuild::outcome VKGSRender::reinitialize_swapchain()
{
	using pbd::swapchain_rebuild::outcome;
	const sizeu previous = m_swapchain_dims;
	m_swapchain_dims.width = m_frame->client_width();
	m_swapchain_dims.height = m_frame->client_height();

	const uptr monitor = pbd_window_monitor();
	const std::string pbd_reason = pbd_note_rebuild(previous, monitor);

	// Reject requests to acquire new swapchain if the window is minimized
	// The NVIDIA driver will spam VK_ERROR_OUT_OF_DATE_KHR if you try to acquire an image from the swapchain and the window is minimized
	// However, any attempt to actually renew the swapchain will crash the driver with VK_ERROR_DEVICE_LOST while the window is in this state
	if (m_swapchain_dims.width == 0 || m_swapchain_dims.height == 0)
	{
		swapchain_unavailable = true;
		return pbd::swapchain_rebuild::without_picture(m_current_frame != nullptr, [this]
			{
				pbd_make_frame_contexts();
			});
	}

	// NOTE: This operation will create a hard sync point
	close_and_submit_command_buffer();
	m_current_command_buffer->reset();
	m_current_command_buffer->begin();

	for (auto &ctx : m_frame_context_storage)
	{
		if (ctx.present_image == umax)
			continue;

		// Release present image by presenting it
		frame_context_cleanup(&ctx);
	}

	// NOTE: frame_context_cleanup alters the queued_frames structure.
	while (!m_queued_frames.empty())
	{
		auto& frame = m_queued_frames.front();
		if (!frame->swap_command_buffer)
		{
			// Drop it
			m_queued_frames.pop_front();
			continue;
		}

		frame_context_cleanup(frame);
	}
	ensure(m_queued_frames.empty());

	// Discard the current upscaling pipeline if any
	m_upscaler.reset();

	// Drain all the queues
	vkDeviceWaitIdle(*m_device);

	// Clean the FBO caches
	for (u32 i = 0; i < m_swapchain->get_swap_image_count(); ++i)
	{
		vk::remove_framebuffers_with_image(m_swapchain->get_image(i));
	}

	// Reset frame context storage
	pbd_drop_readbacks();
	for (auto& ctx : m_frame_context_storage)
	{
		ctx.destroy(*m_device);
	}
	m_current_frame = nullptr;
	m_max_async_frames = 0;
	m_current_queue_index = 0;
	m_frame_context_storage.clear();

	// PBD: the game host can move the render window into a top-level window of its own (Emu/PBD/platform/windows/pbd_game_host_window.h);
	// a driver that loses the surface on such a move gets a new surface for the same window instead of ending the game.
	if (m_pbd_surface_lost)
	{
		const bool replaced = m_swapchain->replace_surface([this]()
			{
#ifdef HAVE_X11
				// Keep the renderer's display connection, even if Qt has replaced the window.
				if (m_display_handle)
					return m_instance.recreate_surface(std::make_pair(m_display_handle, m_frame->x11_window_id()));
#endif
				return m_instance.recreate_surface(m_frame->handle());
			});
		rsx_log.warning("PBD swapchain: the window surface was lost and %s.", replaced ? "was created again" : "could not be created again");
		if (!replaced)
		{
			// The surface stays lost, so the next try asks for one again.
			swapchain_unavailable = true;
			return outcome::refused;
		}
		m_pbd_surface_lost = false;
	}

	// Rebuild swapchain. Old swapchain destruction is handled by the init_swapchain call
	if (!m_swapchain->init(m_swapchain_dims.width, m_swapchain_dims.height))
	{
		rsx_log.warning("Swapchain initialization failed. Request ignored [%dx%d]", m_swapchain_dims.width, m_swapchain_dims.height);
		// PBD: no frame context is left, so flip() tries again a bounded number of times and nothing is acquired or
		// presented meanwhile; a swapchain the driver keeps refusing logs as sparsely as the present results. A surface the
		// driver called lost while making it is created again before the next try instead of being refused every time.
		if (m_swapchain->last_create_result() == VK_ERROR_SURFACE_LOST_KHR)
			m_pbd_surface_lost = true;
		if (pbd::swapchain_rebuild::log_status(++m_pbd_failed_rebuilds))
			rsx_log.error("PBD present: no swapchain could be made in place of swapchain %u (rebuilt for %s; %u failures so far)",
				m_pbd_swapchain_number, pbd_reason, m_pbd_failed_rebuilds);
		swapchain_unavailable = true;
		// PBD: the window or its surface lost its size during the teardown, so the driver was never asked to create.
		auto* wsi = dynamic_cast<vk::swapchain_WSI*>(m_swapchain.get());
		if (wsi && !m_pbd_surface_lost && !wsi->is_headless() && wsi->last_create_result() == VK_SUCCESS)
		{
			return pbd::swapchain_rebuild::without_picture(false, [this]
				{
					pbd_make_frame_contexts();
				});
		}
		return outcome::refused;
	}

	pbd_make_frame_contexts();

	// Prepare new swapchain images for use
	for (u32 i = 0; i < m_swapchain->get_swap_image_count(); ++i)
	{
		const auto target_layout = m_swapchain->get_optimal_present_layout();
		const auto target_image = m_swapchain->get_image(i);
		VkClearColorValue clear_color{};
		VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

		vk::change_image_layout(*m_current_command_buffer, target_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, range);
		vkCmdClearColorImage(*m_current_command_buffer, target_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear_color, 1, &range);
		vk::change_image_layout(*m_current_command_buffer, target_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, target_layout, range);
	}

	// Will have to block until rendering is completed
	vk::fence resize_fence(*m_device);

	// Flush the command buffer
	close_and_submit_command_buffer(&resize_fence);
	vk::wait_for_fence(&resize_fence);

	m_current_command_buffer->reset();
	m_current_command_buffer->begin();

	swapchain_unavailable = false;
	should_reinitialize_swapchain = false;
	m_vsync_mode = g_cfg.video.vsync;
	m_pbd_monitor = monitor;
	// A rebuild on every flip logs its swapchains as sparsely as its present results.
	if (pbd::swapchain_rebuild::log_status(++m_pbd_swapchain_number))
		pbd_log_window("rebuilt for " + pbd_reason);
	return outcome::ready;
}

bool VKGSRender::present(vk::frame_context_t* ctx)
{
	ensure(ctx->present_image != umax);

	// Partial CS flush
	ctx->swap_command_buffer->flush();

	bool queued = false;
	if (!swapchain_unavailable)
	{
		// PBD (record only): the queue-present call itself, inside the "vulkan_flip" scope of the same frame.
		pbd::ordinary_metrics::scope measure_present(4, "vulkan_queue_present");
		const VkResult error = m_swapchain->present(ctx->present_wait_semaphore, ctx->present_image);
		if (error != VK_SUCCESS)
			pbd_log_status("present", error);
		switch (error)
		{
		case VK_SUCCESS:
			queued = true;
			break;
		case VK_SUBOPTIMAL_KHR:
			queued = true;
#ifndef ANDROID
			pbd_suboptimal();
#endif
			break;
		case VK_ERROR_OUT_OF_DATE_KHR:
			swapchain_unavailable = true;
			break;
		case VK_ERROR_SURFACE_LOST_KHR:
			// PBD: made again for the same window by reinitialize_swapchain.
			rsx_log.warning("VkPresent returned VK_ERROR_SURFACE_LOST_KHR. The window surface is created again.");
			m_pbd_surface_lost = true;
			swapchain_unavailable = true;
			break;
		default:
			// Other errors not part of rpcs3. This can be caused by 3rd party injectors with bad code, of which we have no control over.
			// Let the application attempt to recover instead of crashing outright.
			rsx_log.error("VkPresent returned unexpected error code %lld. Will attempt to recreate the swapchain. Please disable 3rd party injector tools.", static_cast<s64>(error));
			swapchain_unavailable = true;
			break;
		}
		// PBD: only a run of frames whose acquire and present both succeeded lets a later suboptimal report rebuild again.
		m_pbd_rebuilds.presented(error == VK_SUCCESS);
	}

	// Presentation image released; reset value
	ctx->present_image = -1;
	return queued;
}

void VKGSRender::advance_queued_frames()
{
	// Check all other frames for completion and clear resources
	check_present_status();

	// Run video memory balancer
	m_device->rebalance_memory_type_usage();
	vk::vmm_check_memory_usage();

	if (const auto resources = res())
	{
		// Surface storage is double buffered and should be safe to tag on frame boundary
		resources->surface_cache.trim(*m_current_command_buffer, vk::vmm_determine_memory_load_severity());

		// Texture cache is also double buffered to prevent use-after-free
		resources->texture_cache.on_frame_end();
	}
	m_samplers_dirty.store(true);

	vk::remove_unused_framebuffers();

	if (const auto resources = res())
	{
		resources->vertex_cache->purge();
	}
	m_current_frame->tag_frame_end();

	m_queued_frames.push_back(m_current_frame);
	ensure(m_queued_frames.size() <= m_max_async_frames);

	m_current_queue_index = (m_current_queue_index + 1) % m_max_async_frames;
	m_current_frame = &m_frame_context_storage[m_current_queue_index];
	m_current_frame->flags |= frame_context_state::dirty;

	vk::advance_frame_counter();
}

bool VKGSRender::queue_swap_request()
{
	ensure(!m_current_frame->swap_command_buffer);
	m_current_frame->swap_command_buffer = m_current_command_buffer;

	if (m_swapchain->is_headless())
	{
		m_swapchain->end_frame(*m_current_command_buffer, m_current_frame->present_image);
		close_and_submit_command_buffer();
	}
	else
	{
		close_and_submit_command_buffer(nullptr,
			m_current_frame->acquire_signal_semaphore,
			m_current_frame->present_wait_semaphore,
			VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
	}

	// Set up a present request for this frame as well
	const bool queued = present(m_current_frame);

	// Grab next cb in line and make it usable
	m_current_command_buffer = m_primary_cb_list.next();
	m_current_command_buffer->reset();
	m_current_command_buffer->begin();

	// Set up new pointers for the next frame
	advance_queued_frames();
	// Cleanup can mark the swapchain unavailable for an older frame after this request succeeded.
	return queued;
}

void VKGSRender::frame_context_cleanup(vk::frame_context_t *ctx)
{
	ensure(ctx->swap_command_buffer);

	// Perform hard swap here
	if (ctx->swap_command_buffer->wait(FRAME_PRESENT_TIMEOUT) != VK_SUCCESS)
	{
		// Lost surface/device, release swapchain
		swapchain_unavailable = true;
	}
	else
	{
		pbd_read_back(ctx);
	}

	// Resource cleanup.
	{
		const auto overlay_manager = RSX(m_ctx)->overlay_manager();
		if (overlay_manager && overlay_manager->has_dirty())
		{
			auto ui_renderer = vk::get_overlay_pass<vk::ui_overlay_renderer>();
			overlay_manager->lock_shared();

			std::vector<u32> uids_to_dispose;
			uids_to_dispose.reserve(overlay_manager->get_dirty().size());

			for (const auto& view : overlay_manager->get_dirty())
			{
				ui_renderer->remove_temp_resources(view->uid);
				uids_to_dispose.push_back(view->uid);
			}

			overlay_manager->unlock_shared();
			overlay_manager->dispose(uids_to_dispose);
		}

		vk::get_resource_manager()->trim();

		vk::reset_global_resources();

		if (ctx->last_frame_sync_time > m_last_heap_sync_time)
		{
			m_last_heap_sync_time = ctx->last_frame_sync_time;

			// Heap cleanup; deallocates memory consumed by the frame if it is still held
			vk::data_heap_manager::restore_snapshot(ctx->heap_snapshot);
		}
	}

	ctx->swap_command_buffer = nullptr;

	// Remove from queued list
	while (!m_queued_frames.empty())
	{
		auto frame = m_queued_frames.front();
		m_queued_frames.pop_front();

		if (frame == ctx)
		{
			break;
		}
	}

	vk::advance_completed_frame_counter();
}

vk::viewable_image* VKGSRender::get_present_source(/* inout */ vk::present_surface_info* info, const rsx::avconf& avconfig)
{
	vk::viewable_image* image_to_flip = nullptr;
	m_pbd_present_src = 0; // Black-frame probe: which path found the present source

	// @FIXME: This entire function needs to be rewritten to go through the texture cache's "upload_texture" routine.
	// That method is not a 1:1 replacement due to handling of insets that is done differently here.

	// Check the surface store first
	const auto format_bpp = rsx::get_format_block_size_in_bytes(info->format);
	const auto overlap_info = res()->surface_cache.get_merged_texture_memory_region(*m_current_command_buffer,
		info->address, info->width, info->height, info->pitch, format_bpp, rsx::surface_access::transfer_read);

	if (!overlap_info.empty())
	{
		const auto& section = overlap_info.back();
		auto surface = vk::as_rtt(section.surface);
		bool viable = false;

		if (section.base_address >= info->address)
		{
			const auto surface_width = surface->get_surface_width<rsx::surface_metrics::samples>();
			const auto surface_height = surface->get_surface_height<rsx::surface_metrics::samples>();

			if (section.base_address == info->address)
			{
				// Check for fit or crop
				viable = (surface_width >= info->width && surface_height >= info->height);
			}
			else
			{
				// Check for borders and letterboxing
				const u32 inset_offset = section.base_address - info->address;
				const u32 inset_y = inset_offset / info->pitch;
				const u32 inset_x = (inset_offset % info->pitch) / format_bpp;

				const u32 full_width = surface_width + inset_x + inset_x;
				const u32 full_height = surface_height + inset_y + inset_y;

				viable = (full_width == info->width && full_height == info->height);
			}

			if (viable)
			{
				image_to_flip = section.surface->get_surface(rsx::surface_access::transfer_read);
				m_pbd_present_src = 1;

				std::tie(info->width, info->height) = rsx::apply_resolution_scale<true>(
					RSX(m_ctx)->resolution_scaling_config,
					std::min(surface_width, info->width),
					std::min(surface_height, info->height));
			}
		}
	}
	else if (auto surface = res()->texture_cache.find_texture_from_dimensions<true>(info->address, info->format);
			 surface && surface->get_width() >= info->width && surface->get_height() >= info->height)
	{
		// Hack - this should be the first location to check for output
		// The render might have been done offscreen or in software and a blit used to display
		image_to_flip = dynamic_cast<vk::viewable_image*>(surface->get_raw_texture());
		m_pbd_present_src = 2;
	}

	// The correct output format is determined by the AV configuration set in CellVideoOutConfigure by the game.
	// 99.9% of the time, this will match the backbuffer fbo format used in rendering/compositing the output.
	// But in some cases, let's just say some devs are creative.
	const auto expected_format = RSX_display_format_to_vk_format(avconfig.format);

	if (!image_to_flip) [[ unlikely ]]
	{
		// Read from cell
		const auto range = utils::address_range32::start_length(info->address, info->pitch * info->height);
		const u32  lookup_mask = rsx::texture_upload_context::blit_engine_dst | rsx::texture_upload_context::framebuffer_storage;
		const auto overlap = res()->texture_cache.find_texture_from_range<true>(range, 0, lookup_mask);

		for (const auto & section : overlap)
		{
			if (!section->is_synchronized())
			{
				section->copy_texture(*m_current_command_buffer, true);
			}
		}

		if (m_current_command_buffer->flags & vk::command_buffer::cb_has_dma_transfer)
		{
			// Submit for processing to lower hard fault penalty
			flush_command_queue();
		}

		res()->texture_cache.invalidate_range(*m_current_command_buffer, range, rsx::invalidation_cause::read);
		image_to_flip = res()->texture_cache.upload_image_simple(*m_current_command_buffer, expected_format, info->address, info->width, info->height, info->pitch);
		m_pbd_present_src = 3;
	}
	else if (image_to_flip->format() != expected_format)
	{
		// Devs are being creative. Force-cast this to the proper pixel layout.
		auto dst_img = res()->texture_cache.create_temporary_subresource_storage(
			RSX_FORMAT_CLASS_COLOR, expected_format, info->width, info->height, 1, 1, 1,
			VK_IMAGE_TYPE_2D, 0, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

		if (dst_img)
		{
			const areai src_rect = { 0, 0, static_cast<int>(info->width), static_cast<int>(info->height) };
			const areai dst_rect = src_rect;

			dst_img->change_layout(*m_current_command_buffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

			if (vk::formats_are_bitcast_compatible(dst_img.get(), image_to_flip))
			{
				vk::copy_image(*m_current_command_buffer, image_to_flip, dst_img.get(), src_rect, dst_rect);
			}
			else
			{
				vk::copy_image_typeless(*m_current_command_buffer, image_to_flip, dst_img.get(), src_rect, dst_rect);
			}

			image_to_flip = dst_img.get();
			m_pbd_present_src += 10;
			res()->texture_cache.dispose_reusable_image(dst_img);
		}
	}

	return image_to_flip;
}

bool VKGSRender::present_frame(const rsx::display_flip_info_t& info)
{
	if (m_device->is_lost())
	{
		// A lost device presents nothing. The core replaces the renderer.
		return false;
	}

	if (!info.emu_flip)
	{
		// Native UI flips are requested from the local task. Submit outstanding work first.
		flush_command_queue(true);
	}

	if (pbd::held_presentation::output().parked())
		return false;
	// PBD: a frame flipped without its draw calls (replay draw skipping) shows nothing new; named apart so the
	// presented-frame intervals can be computed over frames that reached the screen.
	pbd::ordinary_metrics::scope measure_flip(4, info.skip_frame ? "vulkan_flip_skipped" : "vulkan_flip", info.emu_flip);
	const u64 pbd_flip = RSX(m_ctx)->display_ctrl().get_flip_index() + pbd::frame_presentation::flip_base.load(std::memory_order_acquire);
	if (info.emu_flip && pbd::fight_timing::requested() && !m_frame->shown())
		pbd::fight_timing::samples.delivered(info.pbd_token.session_epoch, info.pbd_token.boundary,
			1, info.pbd_token.live, false, false);
	if (info.emu_flip)
		pbd::frame_presentation::last_reported_flip.store(pbd_flip, std::memory_order_release);
	// Check swapchain condition/status
	if (!m_swapchain->supports_automatic_wm_reports())
	{
		if (m_swapchain_dims.width != m_frame->client_width() + 0u ||
			m_swapchain_dims.height != m_frame->client_height() + 0u)
		{
			swapchain_unavailable = true;
		}
	}

	if (m_vsync_mode != g_cfg.video.vsync)
	{
		swapchain_unavailable = true;
	}

	if (swapchain_unavailable || should_reinitialize_swapchain)
	{
		// Reinitializing the swapchain is a failable operation. However, not all failures are fatal (e.g minimized window).
		// In the worst case, we can have the driver refuse to create the swapchain while we already deleted the previous one.
		// After a refusal the frame can still be submitted without presenting.
		if (!pbd_rebuild_swapchain())
		{
			if (m_device->is_lost())
				return false;
			if (Emu.IsStopped())
			{
				m_frame->flip(m_context, true);
				return false;
			}
		}
	}

	m_profiler.start();

	ensure(m_current_frame, "Invalid swapchain setup. Resizing the game window failed.");

	if (m_current_frame == &m_aux_frame_context)
	{
		m_current_frame = &m_frame_context_storage[m_current_queue_index];
		if (m_current_frame->swap_command_buffer)
		{
			// Its possible this flip request is triggered by overlays and the flip queue is in undefined state
			frame_context_cleanup(m_current_frame);
		}

		// Swap aux storage and current frame; aux storage should always be ready for use at all times
		m_current_frame->grab_resources(m_aux_frame_context);
	}
	else if (m_current_frame->swap_command_buffer)
	{
		if (info.stats.draw_calls > 0)
		{
			// This can be 'legal' if the window was being resized and no polling happened because of swapchain_unavailable flag
			rsx_log.error("Possible data corruption on frame context storage detected");
		}

		// There were no draws and back-to-back flips happened
		frame_context_cleanup(m_current_frame);
	}

	// PBD: also ends a flip whose acquire found no size or no available image.
	const auto flip_without_present = [&]()
	{
		if (info.emu_flip && pbd::frame_presentation::queue_tags_enabled())
			pbd::frame_presentation::tag_trace::get().token_state(info.skip_frame ? "image_withheld" : "faulted",
				info.pbd_token, pbd_flip, info.skip_frame ? "frame_skip_or_replay_withhold" : "swapchain_unavailable");
		if (!info.skip_frame)
		{
			ensure(m_current_frame->present_image == umax);

			pbd_queue_unshown_frame();
		}

		m_frame->flip(m_context, true);
	};

	if (info.skip_frame || swapchain_unavailable)
	{
		flip_without_present();
		return false;
	}

	const auto& display_buffer = m_ctx->display_buffers[info.buffer];
	u32 buffer_width = display_buffer.width;
	u32 buffer_height = display_buffer.height;
	u32 buffer_pitch = display_buffer.pitch;

	u32 av_format;
	const auto& avconfig = g_fxo->get<rsx::avconf>();

	if (!buffer_width)
	{
		buffer_width = avconfig.resolution_x;
		buffer_height = avconfig.resolution_y;
	}

	if (avconfig.state)
	{
		av_format = avconfig.get_compatible_gcm_format();
		if (!buffer_pitch)
			buffer_pitch = buffer_width * avconfig.get_bpp();

		const size2u video_frame_size = avconfig.video_frame_size();
		buffer_width = std::min(buffer_width, video_frame_size.width);
		buffer_height = std::min(buffer_height, video_frame_size.height);
	}
	else
	{
		av_format = CELL_GCM_TEXTURE_A8R8G8B8;
		if (!buffer_pitch)
			buffer_pitch = buffer_width * 4;
	}

	// Scan memory for required data. This is done early to optimize waiting for the driver image acquire below.
	vk::viewable_image* image_to_flip = nullptr;
	vk::viewable_image* image_to_flip2 = nullptr;

	if (res() && info.buffer < m_ctx->display_buffers_count && buffer_width && buffer_height)
	{
		vk::present_surface_info present_info
		{
			.address = rsx::get_address(m_ctx, display_buffer.offset, CELL_GCM_LOCATION_LOCAL),
			.format = av_format,
			.width = buffer_width,
			.height = buffer_height,
			.pitch = buffer_pitch,
			.eye = 0
		};
		image_to_flip = get_present_source(&present_info, avconfig);

		if (avconfig.stereo_enabled) [[unlikely]]
		{
			const auto [unused, min_expected_height] = rsx::apply_resolution_scale<true>(RSX(m_ctx)->resolution_scaling_config, RSX_SURFACE_DIMENSION_IGNORED, buffer_height + 30);
			if (image_to_flip->height() < min_expected_height)
			{
				// Get image for second eye
				const u32 image_offset = (buffer_height + 30) * buffer_pitch + display_buffer.offset;
				present_info.width = buffer_width;
				present_info.height = buffer_height;
				present_info.address = rsx::get_address(m_ctx, image_offset, CELL_GCM_LOCATION_LOCAL);
				present_info.eye = 1;

				image_to_flip2 = get_present_source(&present_info, avconfig);
			}
			else
			{
				// Account for possible insets
				const auto [unused2, scaled_buffer_height] = rsx::apply_resolution_scale<true>(RSX(m_ctx)->resolution_scaling_config, RSX_SURFACE_DIMENSION_IGNORED, buffer_height);
				buffer_height = std::min<u32>(image_to_flip->height() - min_expected_height, scaled_buffer_height);
			}
		}

		buffer_width = present_info.width;
		buffer_height = present_info.height;
	}

	if (info.emu_flip)
	{
		RSX(m_ctx)->display_ctrl().evaluate_cpu_usage_reduction_limits();
	}

	// Prepare surface for new frame
	ensure(m_current_frame->present_image == umax);
	ensure(m_current_frame->swap_command_buffer == nullptr);

	using pbd::swapchain_rebuild::acquisition;
	const auto acquire = [&](u64 wait_us)
	{
		const auto status = pbd::swapchain_rebuild::acquire_image(m_current_frame->present_image, VK_SUCCESS, VK_SUBOPTIMAL_KHR, [&](u32* image)
		{
			return m_swapchain->acquire_next_swapchain_image(m_current_frame->acquire_signal_semaphore, wait_us * 1000, image);
		});
		switch (status)
		{
		case VK_SUCCESS:
			return acquisition::ready;
		case VK_TIMEOUT:
		case VK_NOT_READY:
			// Shutdown joins this thread; an unmapped surface may never release another image.
			if (Emu.IsStopped())
				return acquisition::stopped;

			// In some cases, after a fullscreen switch, the driver only allows N-1 images to be acquirable, where N = number of available swap images.
			// This means that any acquired images have to be released
			// before acquireNextImage can return successfully. This is despite the driver reporting 2 swap chain images available
			// This makes fullscreen performance slower than windowed performance as throughput is lowered due to losing one presentable image
			// Found on AMD Crimson 17.7.2
			return acquisition::busy;
		case VK_SUBOPTIMAL_KHR:
			pbd_log_status("acquire", status);
			pbd_suboptimal();
			return acquisition::ready;
		case VK_ERROR_OUT_OF_DATE_KHR:
			pbd_log_status("acquire", status);
			rsx_log.warning("vkAcquireNextImageKHR failed with VK_ERROR_OUT_OF_DATE_KHR. Flip request ignored until surface is recreated.");
			swapchain_unavailable = true;
			return acquisition::lost;
		case VK_ERROR_SURFACE_LOST_KHR:
			// PBD: the game host moved the render window (Emu/PBD/platform/windows/pbd_game_host_window.h) and the driver dropped its surface.
			pbd_log_status("acquire", status);
			rsx_log.warning("vkAcquireNextImageKHR failed with VK_ERROR_SURFACE_LOST_KHR. The window surface is created again.");
			m_pbd_surface_lost = true;
			swapchain_unavailable = true;
			return acquisition::lost;
		default:
			return vk::die_with_error(status) ? acquisition::stopped : acquisition::ready;
		}
	};
	const auto replace = [&]
	{
		// The driver can refuse a replacement while the window moves. Submit unshown until a later flip.
		if (!pbd_rebuild_swapchain())
		{
			if (m_device->is_lost())
				return acquisition::stopped;
			if (Emu.IsStopped())
			{
				m_frame->flip(m_context, true);
				return acquisition::stopped;
			}
		}
		ensure(m_current_frame, "Could not reinitialize swapchain after VK_ERROR_OUT_OF_DATE_KHR or VK_ERROR_SURFACE_LOST_KHR!");

		// PBD: a window with no size keeps the swapchain, which every acquire would call out of date again until the window
		// has a size; the frame ends without presenting instead, as at the start of flip().
		return swapchain_unavailable ? acquisition::unavailable : acquisition::ready;
	};
	const auto acquired = pbd::swapchain_rebuild::acquire_for_flip(m_swapchain->get_swap_image_count() <= 2, m_pbd_no_image,
		[] { return pbd::steady_us(); }, acquire, [&] { check_present_status(); }, replace);
	if (acquired != acquisition::ready)
	{
		if (acquired == acquisition::stopped)
			return false;
		if (acquired == acquisition::expired && !std::exchange(m_pbd_no_image, true))
			rsx_log.warning("PBD swapchain: no image became available. Frames are submitted without being shown until one does.");
		flip_without_present();
		return false;
	}

	// Confirm that the driver did not silently fail
	ensure(m_current_frame->present_image != umax);
	m_pbd_no_image = false;

	// Calculate output dimensions. Done after swapchain acquisition in case it was recreated.
	const auto image_size = pbd::surface::render_size<sizeu>(*m_swapchain);
	areai aspect_ratio;
	if (!g_cfg.video.stretch_to_display_area)
	{
		const auto converted = avconfig.aspect_convert_region({ buffer_width, buffer_height }, image_size);
		aspect_ratio = static_cast<areai>(converted);
	}
	else
	{
		aspect_ratio = { 0, 0, s32(image_size.width), s32(image_size.height) };
	}
	// PBD: a 4:3 player sees the picture in a 4:3 rectangle. PBD's overlays are drawn over it (over_picture), the emulator's own
	// over the area a 16:9 picture has.
	const areai overlay_area = aspect_ratio;
	if (pbd::display_shape::requested() == pbd::display_shape::shape::standard && pbd::supported_title::running())
	{
		aspect_ratio = static_cast<areai>(avconfig.aspect_convert_region({buffer_width, buffer_height}, image_size, pbd::display_shape::standard_aspect));
	}

	// Blit contents to screen..
	VkImage target_image = m_swapchain->get_image(m_current_frame->present_image);
	const auto present_layout = m_swapchain->get_optimal_present_layout();

	const VkImageSubresourceRange subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkImageLayout target_layout = present_layout;

	VkRenderPass single_target_pass = VK_NULL_HANDLE;
	vk::framebuffer_holder* direct_fbo = nullptr;
	rsx::simple_array<vk::viewable_image*> calibration_src;

	rsx::overlays::fontmgr::next_frame();
	const auto overlay_manager = RSX(m_ctx)->overlay_manager();
	const bool has_overlay = (overlay_manager && overlay_manager->has_visible());
	const bool user_asked_for_screenshot = g_user_asked_for_screenshot.exchange(false);
	const bool user_is_recording = (g_recording_mode != recording_mode::stopped && m_frame->can_consume_frame());
	const bool pbd_capture = info.emu_flip && pbd::frame_presentation::capture::get().wants_frame() &&
		pbd::frame_presentation::fits_present_image(buffer_width, buffer_height, pbd::diagnostics::configured_limits()[4]);
	if (info.emu_flip && pbd::frame_presentation::queue_tags_enabled())
		pbd::frame_presentation::tag_trace::get().present(info.pbd_context, pbd_flip, info.buffer, info.pbd_sequence, info.pbd_boundary, info.pbd_live);
#ifdef PBD_DIAGNOSTIC_BUILD
	const bool pbd_identity_capture = info.emu_flip && pbd::frame_presentation::identity_capture::get().wants_frame(pbd_flip,
														   info.pbd_context, info.pbd_sequence, info.pbd_boundary, info.pbd_live, info.pbd_token);
	const bool pbd_target_capture = info.emu_flip && pbd::frame_presentation::target_capture::get().wants_frame(pbd_flip, info.pbd_token);
	const bool pbd_exact_capture = pbd_identity_capture || pbd_target_capture;
#else
	constexpr bool pbd_exact_capture = false;
#endif
	const u64 pbd_photo_generation = static_cast<u64>(Emu.GetEmulationIdentifier());
	const u64 pbd_photo_ticket = info.emu_flip ? pbd::custom_photo::pending.wants_frame(pbd_photo_generation, pbd_flip) : 0;
	if (pbd_photo_ticket)
		pbd_photo_record(image_to_flip, buffer_width, buffer_height, pbd_photo_ticket, pbd_photo_generation, pbd_flip);
	const bool need_media_capture = user_asked_for_screenshot || user_is_recording || pbd_capture || pbd_exact_capture;

	const auto render_overlays = [&](vk::framebuffer_holder* fbo, const areau& area, const areau& picture, bool capture)
	{
		if (!has_overlay) return;

		// Lock to avoid modification during run-update chain
		auto ui_renderer = vk::get_overlay_pass<vk::ui_overlay_renderer>();
		std::lock_guard lock(*overlay_manager);

		const areau display_area = {0, 0, static_cast<u32>(image_size.width), static_cast<u32>(image_size.height)};
		for (const auto& view : overlay_manager->get_views())
		{
			if (capture && view->screen_only)
				continue;
			const areau render_area = view->over_picture ? picture : view->use_window_space ? display_area :
			                                                                                  area;
			ui_renderer->run(*m_current_command_buffer, render_area, fbo, fbo->info.renderPass, m_texture_upload_buffer_ring_info, *view.get(), capture);
		}
	};

	// WARNING: We have to do this here. We cannot touch the acquired image on the CB and then do a hard sync on it before it is submitted to the presentation engine.
	// That introduces a WRITE_AFTER_PRESENT (from the previous present) when we later try to present on a different CB
	const auto capture_media = [&]()
	{
		pbd::clips::synchronous_readback<pbd::frame_readback> shot;
		vk::image* image_to_copy = image_to_flip;

		const bool asynchronous = user_is_recording && m_frame->asynchronous_capture() && !user_asked_for_screenshot && !pbd_capture && !pbd_exact_capture;
		// PBD: a 4:3 player's clip composes the emulator's own overlays on the 16:9 area around the picture, as the screen shows
		// them, and PBD's on the picture; the display buffer sits at clip_canvas.buffer_left and the clip reads only its columns
		// (pbd_display_shape.h).
		const auto clip_canvas = asynchronous && pbd::supported_title::running() ?
		                             pbd::display_shape::clip_canvas(pbd::display_shape::requested(), buffer_width) :
		                             pbd::display_shape::capture_canvas{buffer_width, 0};
		const bool with_overlays = !pbd_capture && !pbd_exact_capture && (g_cfg.video.record_with_overlays || asynchronous) && has_overlay;
		pbd::clip_readback* clip_slot = nullptr;
		vk::framebuffer_holder* sshot_fbo = nullptr;

		// PBD: what the capture allocates is made before its first command. A refusal drops the picture and not the flip.
		const auto prepare = [&]()
		{
			if (!buffer_width || !buffer_height || pbd::pixel_order_of(image_to_flip->format()) == pbd::pixel_order::unknown)
				return false;
			if (asynchronous)
			{
				clip_slot = clips_prepare(image_to_flip->format(), buffer_width, buffer_height);
				if (!clip_slot)
					return false;
			}
			else if (!shot.prepare(*m_device, usz{buffer_width} * buffer_height * 4))
				return false;
			if (!with_overlays)
				return true;

			const u32 recording_width = image_to_flip->width() + 2 * clip_canvas.buffer_left;
			if (recording_width > m_device->gpu().get_limits().maxImageDimension2D)
				return false;
			if (m_overlay_recording_img)
			{
				// Validate
				if (m_overlay_recording_img->format() != image_to_flip->format() ||
					m_overlay_recording_img->width() != recording_width ||
					m_overlay_recording_img->height() != image_to_flip->height())
				{
					// Dispose correctly
					vk::remove_framebuffers_with_image(m_overlay_recording_img.get());
					vk::get_resource_manager()->dispose(m_overlay_recording_img);
				}
			}

			if (!m_overlay_recording_img)
			{
				auto image = std::make_unique<vk::image>(*m_device, m_device->get_memory_mapping().device_local, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
					VK_IMAGE_TYPE_2D, image_to_flip->format(), recording_width, image_to_flip->height(), 1, 1, 1, VK_SAMPLE_COUNT_1_BIT,
					VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
					vk::VK_IMAGE_CREATE_ALLOW_NULL_RPCS3 | vk::VK_IMAGE_CREATE_IGNORE_VMEM_PRESSURE_RPCS3, VMM_ALLOCATION_POOL_SYSTEM);
				if (!image->value)
					return false;
				m_overlay_recording_img = std::move(image);
			}

			const vk::optional_allocations optional;
			const auto key = vk::get_renderpass_key(m_overlay_recording_img->format());
			const auto pass = vk::get_renderpass(*m_device, key);
			if (!pass)
				return false;

			sshot_fbo = vk::get_framebuffer(*m_device, clip_canvas.width, buffer_height, VK_FALSE, pass, {m_overlay_recording_img.get()});
			if (optional.refused() || !sshot_fbo->value)
			{
				vk::remove_framebuffers_with_image(m_overlay_recording_img.get());
				return false;
			}
			return true;
		};
		if (!pbd::clips::submit_readback(prepare))
		{
			if (user_asked_for_screenshot)
				screenshot_log.error("Failed to save screenshot: could not read the frame");
			if (user_is_recording)
				g_fxo->get<utils::video_provider>().frame_dropped();
			return;
		}

		u32 clip_left = 0;
		if (with_overlays)
		{
			m_overlay_recording_img->change_layout(*m_current_command_buffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
			const auto layout = image_to_flip->current_layout;
			vk::change_image_layout(*m_current_command_buffer, image_to_flip, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

			const areai rect = areai(0, 0, buffer_width, buffer_height);
			clip_left = clip_canvas.buffer_left;
			const areai placed = areai(static_cast<s32>(clip_left), 0, static_cast<s32>(clip_left + buffer_width), buffer_height);
			vk::copy_image(*m_current_command_buffer, image_to_flip, m_overlay_recording_img.get(), rect, placed);

			vk::change_image_layout(*m_current_command_buffer, image_to_flip, layout);
			m_overlay_recording_img->change_layout(*m_current_command_buffer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

			sshot_fbo->add_ref();
			render_overlays(sshot_fbo, areau(0, 0, clip_canvas.width, buffer_height), static_cast<areau>(placed), true);
			sshot_fbo->release();

			image_to_copy = m_overlay_recording_img.get();
		}

		if (asynchronous)
		{
			clips_record(*clip_slot, *image_to_copy, clip_left);
		}
		else
		{
			shot.pixels.copy_area(*m_current_command_buffer, *image_to_copy, 0, buffer_width, buffer_height);

			auto& sshot_frame = shot.frame;
#ifdef PBD_DIAGNOSTIC_BUILD
			const bool pbd_device_fence = pbd_exact_capture && pbd::frame_presentation::queue_tags_enabled();
			const char* pbd_fence_name = pbd_device_fence ? "flush_command_queue_hard_sync+device_wait_idle" : "flush_command_queue_hard_sync";
			VkResult pbd_fence = VK_SUCCESS;
#endif
			// A hard sync here is out of sequence. Driver management could delete temporary resources too early.
			{
				struct resume_driver
				{
					vk::driver_manager_thread& driver;
					~resume_driver()
					{
						driver.set_enabled(true);
					}
				} resume{g_fxo->get<vk::driver_manager_thread>()};
				resume.driver.set_enabled(false);
				flush_command_queue(true);
#ifdef PBD_DIAGNOSTIC_BUILD
				// Exact capture additionally waits for the whole device before the host read.
				if (pbd_device_fence)
					pbd_fence = vkDeviceWaitIdle(*m_device);
#endif
				memcpy(sshot_frame.data(), shot.mapped, sshot_frame.size());
			}
			const bool is_bgra = pbd::pixel_order_of(image_to_copy->format()) == pbd::pixel_order::bgra;
			if (pbd_capture)
				pbd::frame_presentation::capture::get().append(sshot_frame, buffer_width, buffer_height, is_bgra, info.buffer, pbd_flip);
#ifdef PBD_DIAGNOSTIC_BUILD
			if (pbd_identity_capture && pbd::frame_presentation::queue_tags_enabled())
				pbd::frame_presentation::tag_trace::get().token_state("readback_complete", info.pbd_token, pbd_flip,
					pbd_fence == VK_SUCCESS ? "captured" : "fence_failed", buffer_width, buffer_height, buffer_pitch, buffer_width * 4,
					static_cast<u32>(image_to_copy->format()), pbd_fence_name);
			if (pbd_identity_capture)
				pbd::frame_presentation::identity_capture::get().append(sshot_frame, buffer_width, buffer_height, is_bgra, info.buffer,
					pbd_flip, buffer_pitch, static_cast<u32>(image_to_copy->format()), pbd_fence_name, pbd_fence == VK_SUCCESS);
			if (pbd_target_capture)
				pbd::frame_presentation::target_capture::get().append(sshot_frame, buffer_width, buffer_height, is_bgra, info.buffer,
					pbd_flip, buffer_pitch, static_cast<u32>(image_to_copy->format()), pbd_fence_name, pbd_fence == VK_SUCCESS);
#endif

			if (user_asked_for_screenshot)
			{
				m_frame->take_screenshot(std::move(sshot_frame), buffer_width, buffer_height, is_bgra);
			}
			else if (user_is_recording)
			{
				m_frame->present_frame(std::move(sshot_frame), buffer_width * 4, buffer_width, buffer_height, is_bgra);
			}
		}
	};
	if (image_to_flip && need_media_capture)
		capture_media();
	else if (user_asked_for_screenshot)
		screenshot_log.error("Failed to save screenshot: no frame");

#ifdef PBD_DIAGNOSTIC_BUILD
	// Black-frame probe (record only; no stall: read back in frame_context_cleanup once this frame completed).
	if (info.emu_flip)
		pbd_black_probe_record(info, image_to_flip, buffer_width, buffer_height, pbd_flip);
#endif

	if (!image_to_flip || aspect_ratio.x1 || aspect_ratio.y1)
	{
		// Clear the window background to black
		target_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		VkClearColorValue clear_black {};

		vk::change_image_layout(*m_current_command_buffer, target_image, present_layout, target_layout, subresource_range);
		vkCmdClearColorImage(*m_current_command_buffer, target_image, target_layout, &clear_black, 1, &subresource_range);

		// Prevent WAW on transfer writes
		vk::insert_image_memory_barrier(
			*m_current_command_buffer,
			target_image,
			target_layout,
			target_layout,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_ACCESS_TRANSFER_WRITE_BIT,
			subresource_range
		);
	}

	const output_scaling_mode output_scaling = g_cfg.video.output_scaling.get();

	if (!m_upscaler || m_output_scaling != output_scaling)
	{
		m_output_scaling = output_scaling;

		if (m_output_scaling == output_scaling_mode::nearest)
		{
			m_upscaler = std::make_unique<vk::nearest_upscale_pass>();
		}
		else if (m_output_scaling == output_scaling_mode::fsr)
		{
			m_upscaler = std::make_unique<vk::fsr_upscale_pass>();
		}
		else
		{
			m_upscaler = std::make_unique<vk::bilinear_upscale_pass>();
		}
	}

	if (image_to_flip)
	{
		const bool use_full_rgb_range_output = g_cfg.video.full_rgb_range_output.get();

		if (!use_full_rgb_range_output || !rsx::fcmp(avconfig.gamma, 1.f) || avconfig.stereo_enabled) [[unlikely]]
		{
			if (image_to_flip) calibration_src.push_back(image_to_flip);
			if (image_to_flip2) calibration_src.push_back(image_to_flip2);

			if (m_output_scaling == output_scaling_mode::fsr && !avconfig.stereo_enabled) // 3D will be implemented later
			{
				// Run upscaling pass before the rest of the output effects pipeline
				// This can be done with all upscalers but we already get bilinear upscaling for free if we just out the filters directly
				VkImageBlit request = {};
				request.srcSubresource = { image_to_flip->aspect(), 0, 0, 1 };
				request.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
				request.srcOffsets[0] = { 0, 0, 0 };
				request.srcOffsets[1] = { s32(buffer_width), s32(buffer_height), 1 };
				request.dstOffsets[0] = { 0, 0, 0 };
				request.dstOffsets[1] = { aspect_ratio.width(), aspect_ratio.height(), 1 };

				for (unsigned i = 0; i < calibration_src.size(); ++i)
				{
					const rsx::flags32_t mode = (i == 0) ? UPSCALE_LEFT_VIEW : UPSCALE_RIGHT_VIEW;
					calibration_src[i] = m_upscaler->scale_output(*m_current_command_buffer, image_to_flip, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, request, mode);
				}
			}

			vk::change_image_layout(*m_current_command_buffer, target_image, target_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, subresource_range);
			target_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

			const auto key = vk::get_renderpass_key(m_swapchain->get_surface_format());
			single_target_pass = vk::get_renderpass(*m_device, key);
			ensure(single_target_pass != VK_NULL_HANDLE);

			direct_fbo = vk::get_framebuffer(*m_device, image_size.width, image_size.height, VK_FALSE, single_target_pass, m_swapchain->get_surface_format(), target_image);
			direct_fbo->add_ref();

			vk::get_overlay_pass<vk::video_out_calibration_pass>()->run(
				*m_current_command_buffer, areau(aspect_ratio), direct_fbo, calibration_src,
				avconfig.gamma, !use_full_rgb_range_output, avconfig.stereo_enabled, single_target_pass);

			direct_fbo->release();
		}
		else
		{
			// Do raw transfer here as there is no image object associated with textures owned by the driver (TODO)
			VkImageBlit rgn = {};
			rgn.srcSubresource = { image_to_flip->aspect(), 0, 0, 1 };
			rgn.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			rgn.srcOffsets[0] = { 0, 0, 0 };
			rgn.srcOffsets[1] = { s32(buffer_width), s32(buffer_height), 1 };
			rgn.dstOffsets[0] = { aspect_ratio.x1, aspect_ratio.y1, 0 };
			rgn.dstOffsets[1] = { aspect_ratio.x2, aspect_ratio.y2, 1 };

			if (target_layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
			{
				vk::change_image_layout(*m_current_command_buffer, target_image, target_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, subresource_range);
				target_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			}

			m_upscaler->scale_output(*m_current_command_buffer, image_to_flip, target_image, target_layout, rgn, UPSCALE_AND_COMMIT | UPSCALE_DEFAULT_VIEW);
		}
	}

	if (g_cfg.video.debug_overlay || has_overlay)
	{
		if (target_layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			// Change the image layout whilst setting up a dependency on waiting for the blit op to finish before we start writing
			VkImageMemoryBarrier barrier = {};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			barrier.oldLayout = target_layout;
			barrier.image = target_image;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.subresourceRange = subresource_range;
			vkCmdPipelineBarrier(*m_current_command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0, nullptr, 0, nullptr, 1, &barrier);

			target_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		}

		if (!direct_fbo)
		{
			const auto key = vk::get_renderpass_key(m_swapchain->get_surface_format());
			single_target_pass = vk::get_renderpass(*m_device, key);
			ensure(single_target_pass != VK_NULL_HANDLE);

			direct_fbo = vk::get_framebuffer(*m_device, image_size.width, image_size.height, VK_FALSE, single_target_pass, m_swapchain->get_surface_format(), target_image);
		}

		direct_fbo->add_ref();

		render_overlays(direct_fbo, areau(overlay_area), areau(aspect_ratio), false);

		if (g_cfg.video.debug_overlay && res())
		{
			const auto num_dirty_textures = res()->texture_cache.get_unreleased_textures_count();
			const auto texture_memory_size = res()->texture_cache.get_texture_memory_in_use() / (1024 * 1024);
			const auto tmp_texture_memory_size = res()->texture_cache.get_temporary_memory_in_use() / (1024 * 1024);
			const auto num_flushes = res()->texture_cache.get_num_flush_requests();
			const auto num_mispredict = res()->texture_cache.get_num_cache_mispredictions();
			const auto num_speculate = res()->texture_cache.get_num_cache_speculative_writes();
			const auto num_misses = res()->texture_cache.get_num_cache_misses();
			const auto num_unavoidable = res()->texture_cache.get_num_unavoidable_hard_faults();
			const auto cache_miss_ratio = static_cast<u32>(ceil(res()->texture_cache.get_cache_miss_ratio() * 100));
			const auto num_texture_upload = res()->texture_cache.get_texture_upload_calls_this_frame();
			const auto num_texture_upload_miss = res()->texture_cache.get_texture_upload_misses_this_frame();
			const auto texture_upload_miss_ratio = res()->texture_cache.get_texture_upload_miss_percentage();
			const auto texture_copies_ellided = res()->texture_cache.get_texture_copies_ellided_this_frame();
			const auto vertex_cache_hit_count = (info.stats.vertex_cache_request_count - info.stats.vertex_cache_miss_count);
			const auto vertex_cache_hit_ratio = info.stats.vertex_cache_request_count
				? (vertex_cache_hit_count * 100) / info.stats.vertex_cache_request_count
				: 0;
			const auto program_cache_lookups = info.stats.program_cache_lookups_total;
			const auto program_cache_ellided = info.stats.program_cache_lookups_ellided;
			const auto program_cache_ellision_rate = program_cache_lookups
				? (program_cache_ellided * 100) / program_cache_lookups
				: 0;

			rsx::overlays::set_debug_overlay_text(fmt::format(
				"Internal Resolution:      %s\n"
				"RSX Load:                 %3d%%\n"
				"draw calls: %17d\n"
				"submits: %20d\n"
				"draw call setup: %12dus\n"
				"vertex upload time: %9dus\n"
				"texture upload time: %8dus\n"
				"draw call execution: %8dus\n"
				"submit and flip: %12dus\n"
				"Unreleased textures: %8d\n"
				"Texture cache memory: %7dM\n"
				"Temporary texture memory: %3dM\n"
				"Flush requests: %13d  = %2d (%3d%%) hard faults, %2d unavoidable, %2d misprediction(s), %2d speculation(s)\n"
				"Texture uploads: %12u (%u from CPU - %02u%%, %u copies avoided)\n"
				"Vertex cache hits: %10u/%u (%u%%)\n"
				"Program cache lookup ellision: %u/%u (%u%%)",
				info.stats.framebuffer_stats.to_string(RSX(m_ctx)->resolution_scaling_config, !m_config.supports_hw_msaa),
				RSX(m_ctx)->get_load(), info.stats.draw_calls, info.stats.submit_count, info.stats.setup_time, info.stats.vertex_upload_time,
				info.stats.textures_upload_time, info.stats.draw_exec_time, info.stats.flip_time,
				num_dirty_textures, texture_memory_size, tmp_texture_memory_size,
				num_flushes, num_misses, cache_miss_ratio, num_unavoidable, num_mispredict, num_speculate,
				num_texture_upload, num_texture_upload_miss, texture_upload_miss_ratio, texture_copies_ellided,
				vertex_cache_hit_count, info.stats.vertex_cache_request_count, vertex_cache_hit_ratio,
				program_cache_ellided, program_cache_lookups, program_cache_ellision_rate)
			);
		}

		direct_fbo->release();
	}

	// On-screen check: the image as it will be presented, overlays included, where the game host reads the screen (no
	// stall: read back once the frame has completed).
	pbd_screen_check_record(target_image, target_layout, subresource_range);

	if (target_layout != present_layout)
	{
		vk::change_image_layout(*m_current_command_buffer, target_image, target_layout, present_layout, subresource_range);
	}

	if (info.emu_flip && !info.skip_frame)
		pbd_hold_present();

	const bool queued = queue_swap_request();
	if (info.emu_flip)
		pbd_note_presented(info, image_to_flip, pbd_flip, buffer_width, buffer_height, buffer_pitch, queued);

	m_ctx->stats.flip_time = m_profiler.duration();

	m_frame->flip(m_context, swapchain_unavailable);
	return true;
}

void VKGSRender::post_present()
{
	// Data sync
	const rsx::surface_scaling_config_t active_res_scaling_config =
	{
		.scale_percent = static_cast<u16>(g_cfg.video.resolution_scale_percent),
		.min_scalable_dimension = static_cast<u16>(g_cfg.video.min_scalable_dimension),
	};

	if (res() && active_res_scaling_config != res()->surface_cache.scaling_config())
	{
		// First, try to reclaim any memory since the res scale upgrade is so memory intensive
		if (const auto severity = vk::vmm_determine_memory_load_severity();
			severity > rsx::problem_severity::low && res()->surface_cache.handle_memory_pressure(*m_current_command_buffer, severity))
		{
			flush_command_queue(true);
		}

		// Then apply the change
		res()->surface_cache.sync_scaling_config(*m_current_command_buffer, active_res_scaling_config);
		RSX(m_ctx)->resolution_scaling_config = active_res_scaling_config;

		// Finally reclaim any unused resources
		if (const auto severity = vk::vmm_determine_memory_load_severity();
			severity > rsx::problem_severity::low && res()->surface_cache.handle_memory_pressure(*m_current_command_buffer, severity))
		{
			flush_command_queue(true);
		}
	}
}
