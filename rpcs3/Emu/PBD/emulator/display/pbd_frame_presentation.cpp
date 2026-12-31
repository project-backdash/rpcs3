#include "stdafx.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Utilities/StrFmt.h"

namespace pbd::frame_presentation
{
	capture::capture() noexcept
	{
		try
		{
#if defined(_WIN32) || defined(__linux__)
			const auto requested = pbd::configuration::current().find_native("PBD_PRESENT_OUTPUT");
			if (!requested || !*requested || !pbd::supported_title::running())
				return;
			if (!open_rows(requested))
				return;
			allowance = diagnostics::run_budget(directory);
			max_bytes = std::min<u64>(512 * diagnostics::mib, allowance->remaining(4));
			const auto text = pbd::json::object_writer{}
			                      .string("type", "header")
			                      .integer("schema", 2)
			                      .string("source", "vulkan_guest_present_source")
			                      .integer("max_frames", frame_limit())
			                      .integer("max_frame_bytes", diagnostics::file::binary_room(*allowance))
			                      .integer("max_bytes", max_bytes)
			                      .boolean("overlays_included", false)
			                      .boolean("timing_perturbed_by_readback", true)
			                      .line();
			enabled = output.write(text.data(), text.size()) == text.size();
#endif
		}
		catch (...)
		{
			enabled = false;
		}
	}

	void capture::append(const std::vector<u8>& pixels, u32 width, u32 height, bool bgra, u32 buffer, u64 flip) noexcept
	{
		// A competing writer can use the remaining space during readback. Remember even a refused extent.
		previous_size = pixels.size();
		if (!wants_frame(previous_size))
			return;
		try
		{
			const u64 size = u64{width} * height * 4;
			if (!valid_extent(pixels, width, height) || size > max_bytes - bytes)
			{
				enabled = false;
				return;
			}
			const auto filename = fmt::format("present-%03u.bin", count);
			if (!write_image(filename, pixels))
			{
				enabled = false;
				return;
			}
			const u32 latest_counter = input_counter.load(std::memory_order_acquire);
			const auto text = pbd::json::object_writer{}
			                      .string("type", "frame")
			                      .integer("index", count)
			                      .string("file", filename)
			                      .integer("width", width)
			                      .integer("height", height)
			                      .integer("bytes", size)
			                      .boolean("is_bgra", bgra)
			                      .integer("buffer", buffer)
			                      .integer("guest_flip_index", flip)
			                      .integer("latest_input_counter", latest_counter)
			                      .integer("steady_ns", steady_ns())
			                      .line();
			if (output.write(text.data(), text.size()) != text.size())
			{
				enabled = false;
				return;
			}
			if (pbd::ordinary_metrics::requested())
				output.close();
			++count;
			bytes += size;
		}
		catch (...)
		{
			enabled = false;
		}
	}
} // namespace pbd::frame_presentation
