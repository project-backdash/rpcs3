// The black-frame probe's readback (Emu/PBD/core/display/pbd_black_probe.h). Only diagnostic builds compile this file.
#include "stdafx.h"
#include "VKGSRender.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Utilities/File.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <mutex>

namespace
{
	// PBD_BLACK_PROBE=<absolute .jsonl>: rows are written on the RSX thread when a sampled frame's swap command buffer has
	// completed. A row holds the brightness of a sparse grid of the frame's image.
	constexpr u32 pbd_bp_grid_x = 32, pbd_bp_grid_y = 18, pbd_bp_samples = pbd_bp_grid_x * pbd_bp_grid_y;
	struct pbd_black_probe_out
	{
		fs::file output;
		std::mutex mutex;
		bool enabled = false;
		pbd_black_probe_out() noexcept
		{
			try
			{
				const auto path = pbd::configuration::current().path("PBD_BLACK_PROBE");
				if (!path.is_absolute() || !output.open(pbd::env::to_utf8(path), fs::write_new + fs::isfile))
					return;
				const auto kinds = pbd::json::object_writer{}.string("1", "post_window").string("2", "in_flight_at_restore").string("3", "baseline").text();
				const auto sources = pbd::json::object_writer{}
				                         .string("0", "none")
				                         .string("1", "surface_store")
				                         .string("2", "texture_cache")
				                         .string("3", "guest_upload")
				                         .string("+10", "force_cast")
				                         .text();
				const std::string header = pbd::json::object_writer{}
				                               .string("type", "header")
				                               .integer("schema", 1)
				                               .integer_array("grid", std::array{pbd_bp_grid_x, pbd_bp_grid_y})
				                               .integer("black_luma", 10)
				                               .value("kinds", kinds)
				                               .value("src", sources)
				                               .line();
				enabled = output.write_checked(header.data(), header.size()) == header.size();
			}
			catch (...)
			{
				enabled = false;
			}
		}
		static pbd_black_probe_out& get()
		{
			static pbd_black_probe_out instance;
			return instance;
		}
		void write(const std::string& text) noexcept
		{
			std::lock_guard lock(mutex);
			if (enabled && output.write_checked(text.data(), text.size()) != text.size())
				enabled = false;
		}
	};
} // namespace

void VKGSRender::pbd_black_probe_record(const rsx::display_flip_info_t& info, vk::viewable_image* image, u32 w, u32 h, u64 flip)
{
	auto& out = pbd_black_probe_out::get();
	if (!out.enabled || info.pbd_probe.why == pbd::black_probe::kind::none)
		return;
	auto* recorded = m_pbd_bp_slots.record(m_frame_context_storage, m_current_frame);
	if (!recorded)
		return;
	auto& slot = *recorded;
	slot.pending = false;
	slot.kind = static_cast<u32>(info.pbd_probe.why);
	slot.marker = info.pbd_probe.marker;
	slot.index = info.pbd_probe.index;
	slot.flip = flip;
	slot.t_ns = pbd::steady_ns();
	slot.src = m_pbd_present_src;
	slot.w = image ? std::min<u32>(w, image->width()) : 0;
	slot.h = image ? std::min<u32>(h, image->height()) : 0;
	slot.fmt = image ? static_cast<u32>(image->format()) : 0;
	if (!image || pbd::pixel_order_of(image->format()) == pbd::pixel_order::unknown || slot.w < pbd_bp_grid_x || slot.h < pbd_bp_grid_y)
	{
		// No source (the window is cleared to black) or an unsampled format: the row is written now, without pixels.
		out.write(pbd::json::object_writer{}
				.string("type", "frame")
				.integer("t_ns", slot.t_ns)
				.integer("kind", slot.kind)
				.integer("marker", slot.marker)
				.integer("index", slot.index)
				.integer("flip", slot.flip)
				.integer("src", slot.src)
				.integer("w", slot.w)
				.integer("h", slot.h)
				.integer("fmt", slot.fmt)
				.boolean("sampled", false)
				.boolean("no_source", !image)
				.line());
		return;
	}
	if (!slot.pixels && !slot.pixels.create(*m_device, pbd_bp_samples * 4))
		return;
	std::array<VkOffset2D, pbd_bp_samples> points{};
	for (u32 y = 0; y < pbd_bp_grid_y; ++y)
	{
		for (u32 x = 0; x < pbd_bp_grid_x; ++x)
			points[y * pbd_bp_grid_x + x] = {static_cast<s32>(((2 * x + 1) * slot.w) / (2 * pbd_bp_grid_x)),
				static_cast<s32>(((2 * y + 1) * slot.h) / (2 * pbd_bp_grid_y))};
	}
	image->push_layout(*m_current_command_buffer, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	slot.pixels.copy_points(*m_current_command_buffer, image->value, points);
	image->pop_layout(*m_current_command_buffer);
	slot.pending = true;
}

void VKGSRender::pbd_black_probe_resolve(vk::frame_context_t* ctx)
{
	auto* recorded = m_pbd_bp_slots.completed(m_frame_context_storage, ctx);
	if (!recorded || !recorded->pending)
		return;
	auto& slot = *recorded;
	slot.pending = false;
	const bool bgra = pbd::pixel_order_of(static_cast<VkFormat>(slot.fmt)) == pbd::pixel_order::bgra;
	const auto* px = slot.pixels.map(pbd_bp_samples * 4);
	if (!px)
		return;
	double sum = 0, sum2 = 0, max_y = 0;
	u32 black = 0;
	for (u32 i = 0; i < pbd_bp_samples; ++i)
	{
		const u8* p = px + i * 4;
		const double r = bgra ? p[2] : p[0], g = p[1], b = bgra ? p[0] : p[2];
		const double y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
		sum += y;
		sum2 += y * y;
		max_y = std::max(max_y, y);
		black += y < 10.0;
	}
	slot.pixels.unmap();
	const double n = pbd_bp_samples;
	const double mean = sum / n;
	const double sd = std::sqrt(std::max(0.0, sum2 / n - mean * mean));
	const u64 done_ns = pbd::steady_ns();
	pbd_black_probe_out::get().write(pbd::json::object_writer{}
			.string("type", "frame")
			.integer("t_ns", slot.t_ns)
			.integer("done_ns", done_ns)
			.integer("kind", slot.kind)
			.integer("marker", slot.marker)
			.integer("index", slot.index)
			.integer("flip", slot.flip)
			.integer("src", slot.src)
			.integer("w", slot.w)
			.integer("h", slot.h)
			.integer("fmt", slot.fmt)
			.boolean("sampled", true)
			.fixed("mean", mean, 2)
			.fixed("sd", sd, 2)
			.fixed("max", max_y, 1)
			.fixed("black_share", black / n, 4)
			.line());
}
