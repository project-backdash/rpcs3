#include "Emu/PBD/emulator/display/pbd_exact_frame_capture.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"
#include "Utilities/StrFmt.h"

#include <string_view>

namespace pbd::frame_presentation
{
	void identity_capture::reject(u64 actual, const char* reason) noexcept
	{
		if (!enabled || finished)
			return;
		const auto text = pbd::json::object_writer{}
		                      .string("type", "rejected")
		                      .integer("requested_guest_flip", requested_flip)
		                      .integer("actual_guest_flip", actual)
		                      .string("reason", reason)
		                      .line();
		output.write(text.data(), text.size());
		output.close();
		finished = true;
	}

	identity_capture::identity_capture() noexcept
	{
		try
		{
#if defined(_WIN32) || defined(__linux__)
			const auto requested = pbd::configuration::current().find_native("PBD_PRESENT_IDENTITY_FLIP");
			const auto legacy = pbd::configuration::current().find_native("PBD_PRESENT_OUTPUT");
			if (!requested || !*requested || !legacy || !*legacy || !pbd::supported_title::running() ||
				!pbd::ordinary_metrics::requested())
				return;
			if (!pbd::env::parse_unsigned(pbd::env::native_string_view(requested), requested_flip, 1000000, 10) || !requested_flip)
				return;
			// PBD_PRESENT_IDENTITY_COUNTER and _SEGMENT select the frame by input counter within a session segment instead.
			const auto counter = pbd::configuration::current().find_native("PBD_PRESENT_IDENTITY_COUNTER");
			const auto segment = pbd::configuration::current().find_native("PBD_PRESENT_IDENTITY_SEGMENT");
			if (counter && *counter)
			{
				if (!segment || !pbd::env::parse_u32_decimal(counter, requested_counter) || !pbd::env::parse_u32_decimal(segment, requested_segment) ||
					requested_segment >= 0x80000000u)
					return;
				counter_selection = true;
				counter_selector = std::make_unique<counter_epoch_selector>(requested_segment, requested_counter);
			}
			if (!open_rows(legacy, "present-identity-v1.jsonl"))
				return;
			const auto* inside = pbd::configuration::current().find("PBD_PRESENT_IDENTITY_ANYTIME");
			anytime = inside && std::string_view(inside) == "1";
			// The last three fields are the format's fixed terms, and readers accept only these values: the image has no
			// overlays, the capture waits for the measured window to close, and the PBD_PRESENT_OUTPUT capture runs
			// unchanged beside it. A diagnostic run with PBD_PRESENT_IDENTITY_ANYTIME=1 writes the same header.
			const auto text =
				pbd::json::object_writer{}
					.string("type", "header")
					.integer("schema", queue_tags_enabled() ? 4u :
									   counter_selection    ? 2u :
															  1u)
					.string("source", "vulkan_guest_present_source")
					.string("selection",
						counter_selection ? (queue_tags_enabled() ? "queued_live_segment_input_counter" : "live_segment_input_counter") : "guest_flip_index")
					.integer("requested_guest_flip", requested_flip)
					.integer("requested_input_counter", requested_counter)
					.integer("requested_segment", requested_segment)
					.integer("max_frames", 1)
					.boolean("overlays_included", false)
					.boolean("requires_closed_measurement", true)
					.boolean("legacy_capture_preserved", true)
					.line();
			enabled = output.write(text.data(), text.size()) == text.size();
#endif
		}
		catch (...)
		{
			enabled = false;
		}
	}

	bool identity_capture::wants_frame(u64 actual, u64 queued_context, u64 queued_sequence, u32 queued_boundary, bool queued_live,
		const frame_tag_queue::record& token) noexcept
	{
		if (!enabled || finished)
			return false;
		if (counter_selection)
		{
			if (queue_tags_enabled() && frame_tags.snapshot().faults)
			{
				reject(actual, "frame_tag_queue_fault");
				return false;
			}
			const u64 context = queue_tags_enabled() ? queued_context : logical_context.load(std::memory_order_acquire);
			if (queue_tags_enabled() && (!queued_live || context == ~u64{0}))
				return false;
			const auto decision = counter_selector->observe(context);
			if (decision == counter_select_result::wait)
				return false;
			if (decision == counter_select_result::reject_segment)
			{
				reject(actual, "requested_segment_missed");
				return false;
			}
			if (decision == counter_select_result::reject_counter)
			{
				reject(actual, "requested_counter_missed");
				return false;
			}
			if (decision == counter_select_result::reject_epoch_ended)
			{
				reject(actual, "requested_counter_epoch_ended");
				return false;
			}
			// A queued selection is valid only for a command whose address the
			// RSX proved (DRIVER_QUEUE by NOP/JUMP chain, FLIP_HEAD by chain).
			if (queue_tags_enabled() && !token.verified())
			{
				reject(actual, "unverified_command_identity");
				return false;
			}
			selected_counter = u32(context);
			selected_boundary = queue_tags_enabled() ? queued_boundary : logical_boundary.load(std::memory_order_acquire);
			selected_sequence = queue_tags_enabled() ? queued_sequence : 0;
		}
		else
		{
			if (actual < requested_flip)
				return false;
			if (actual > requested_flip)
			{
				reject(actual, "requested_flip_missed");
				return false;
			}
			selected_counter = input_counter.load(std::memory_order_acquire);
		}
		if (!anytime && !pbd::ordinary_metrics::capture_allowed())
		{
			reject(actual, "measurement_not_closed");
			return false;
		}
		selected_token = token;
		selected_flip = actual;
		return true;
	}

	void identity_capture::append(const std::vector<u8>& pixels, u32 width, u32 height, bool bgra, u32 buffer, u64 flip, u32 guest_pitch, u32 format,
		const char* fence, bool fence_ok) noexcept
	{
		if (!enabled || finished || flip != selected_flip)
			return;
		if (!fence_ok)
		{
			reject(flip, "readback_fence_failed");
			return;
		}
		try
		{
			const u64 size = u64{width} * height * 4;
			if (!valid_extent(pixels, width, height))
			{
				reject(flip, "invalid_image_extent");
				return;
			}
			if (!write_image("present-identity-v1.bin", pixels))
			{
				reject(flip, "image_write_failed");
				return;
			}
			const auto& t = selected_token;
			const u32 latest_counter = input_counter.load(std::memory_order_acquire);
			const auto text = pbd::json::object_writer{}
			                      .string("type", "frame")
			                      .integer("index", 0)
			                      .string("file", "present-identity-v1.bin")
			                      .integer("width", width)
			                      .integer("height", height)
			                      .integer("bytes", size)
			                      .boolean("is_bgra", bgra)
			                      .integer("buffer", buffer)
			                      .integer("guest_flip_index", flip)
			                      .integer("latest_input_counter", latest_counter)
			                      .integer("selected_input_counter", selected_counter)
			                      .integer("selected_segment", requested_segment)
			                      .integer("selected_boundary", selected_boundary)
			                      .integer("selected_tag_sequence", selected_sequence)
			                      .integer("session_epoch", t.session_epoch)
			                      .integer("represented_tick", t.represented_tick)
			                      .integer("replay_generation", t.replay_generation)
			                      .integer("render_serial", t.render_serial)
			                      .integer("tick_flip_index", t.tick_flip_index)
			                      .boolean("token_live", t.live)
			                      .integer("fifo_address", t.fifo_address)
			                      .integer("entry_current", t.entry_current)
			                      .integer("gcm_context", t.gcm_context)
			                      .integer("chain_words", t.chain_words)
			                      .integer("fifo_generation", t.fifo_generation)
			                      .string("command", command_state_name(t.command))
			                      .integer("flip_head_address", t.flip_head_address)
			                      .boolean("flip_head_verified", t.flip_head_verified)
			                      .boolean("token_verified", t.verified())
			                      .integer("buffer_generation", t.buffer_generation)
			                      .integer("request_serial", t.request_serial)
			                      .integer("caller_thread", t.caller_thread)
			                      .integer("guest_pitch", guest_pitch)
			                      .integer("capture_pitch", width * 4)
			                      .integer("format", format)
			                      .string("readback_fence", fence)
			                      .boolean("counter_selection", counter_selection)
			                      .boolean("queue_tagged", queue_tags_enabled())
			                      .integer("steady_ns", steady_ns())
			                      .line();
			output.write(text.data(), text.size());
			output.close();
			finished = true;
		}
		catch (...)
		{
			reject(flip, "capture_exception");
		}
	}

	void target_capture::row(const std::string& text) noexcept
	{
		if (enabled)
			output.write(text.data(), text.size());
	}

	void target_capture::close_target(usz i, const char* type, const char* reason) noexcept
	{
		row(pbd::json::object_writer{}
				.string("type", type)
				.integer("target_offset", offsets[i])
				.integer("segment", segment)
				.string("reason", reason)
				.line());
		done[i] = true;
	}

	target_capture::target_capture() noexcept
	{
		try
		{
#if defined(_WIN32) || defined(__linux__)
			const auto list = pbd::configuration::current().find_native("PBD_PRESENT_TARGET_OFFSETS");
			const auto seg = pbd::configuration::current().find_native("PBD_PRESENT_TARGET_SEGMENT");
			const auto legacy = pbd::configuration::current().find_native("PBD_PRESENT_OUTPUT");
			if (!list || !*list || !seg || !*seg || !legacy || !*legacy ||
				!pbd::supported_title::running() || !queue_tags_enabled())
				return;
			u64 n = 0;
			if (!pbd::env::parse_unsigned(pbd::env::native_string_view(seg), n, 1000000, 10))
				return;
			segment = static_cast<u32>(n);
			for (pbd::env::native_string_view rest(list);;)
			{
				const auto comma = rest.find(',');
				if (!pbd::env::parse_unsigned(rest.substr(0, comma), n, 1000000, 10))
					return;
				offsets.push_back(static_cast<u32>(n));
				if (comma == rest.npos)
					break;
				rest.remove_prefix(comma + 1);
			}
			std::sort(offsets.begin(), offsets.end());
			offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
			if (offsets.empty() || offsets.size() > 16)
				return;
			done.assign(offsets.size(), false);
			if (!open_rows(legacy, "present-targets-v1.jsonl"))
				return;
			enabled = true;
			row(pbd::json::object_writer{}
					.string("type", "header")
					.integer("schema", 1)
					.string("source", "vulkan_guest_present_source")
					.string("key", "segment_offset")
					.integer("segment", segment)
					.integer_array("offsets", offsets)
					.boolean("overlays_included", false)
					.string("identity", "fifo_command_address")
					.line());
#endif
		}
		catch (...)
		{
			enabled = false;
		}
	}

	target_capture::~target_capture()
	{
		for (usz i = 0; i < offsets.size(); i++)
			if (enabled && !done[i])
				close_target(i, "missed", "no_live_presented_flip");
	}

	bool target_capture::wants_frame(u64 flip, const frame_tag_queue::record& token) noexcept
	{
		if (!enabled || finished)
			return false;
		if (frame_tags.snapshot().faults)
		{
			for (usz i = 0; i < offsets.size(); i++)
				if (!done[i])
					close_target(i, "rejected", "frame_tag_queue_fault");
			finished = true;
			return false;
		}
		if (!token.live || token.token_segment != segment)
			return false;
		for (usz i = 0; i < offsets.size(); i++)
		{
			if (done[i] || offsets[i] != token.segment_offset)
				continue;
			if (!token.verified())
			{
				close_target(i, "rejected", "unverified_command_identity");
				return false;
			}
			selected = static_cast<int>(i);
			selected_flip = flip;
			selected_token = token;
			return true;
		}
		return false;
	}

	void target_capture::append(const std::vector<u8>& pixels, u32 width, u32 height, bool bgra, u32 buffer, u64 flip, u32 guest_pitch, u32 format,
		const char* fence, bool fence_ok) noexcept
	{
		if (!enabled || selected < 0 || flip != selected_flip)
			return;
		const usz i = static_cast<usz>(selected);
		selected = -1;
		try
		{
			if (!fence_ok)
			{
				close_target(i, "rejected", "readback_fence_failed");
				return;
			}
			const u64 size = u64{width} * height * 4;
			if (!valid_extent(pixels, width, height))
			{
				close_target(i, "rejected", "invalid_image_extent");
				return;
			}
			const auto name = fmt::format("present-target-o%u.bin", offsets[i]);
			if (!write_image(name, pixels))
			{
				close_target(i, "rejected", "image_write_failed");
				return;
			}
			const auto& t = selected_token;
			row(pbd::json::object_writer{}
					.string("type", "frame")
					.integer("target_offset", offsets[i])
					.string("file", name)
					.integer("width", width)
					.integer("height", height)
					.integer("bytes", size)
					.boolean("is_bgra", bgra)
					.integer("buffer", buffer)
					.integer("guest_flip_index", flip)
					.integer("segment", t.token_segment)
					.integer("segment_offset", t.segment_offset)
					.integer("counter", t.token_counter)
					.integer("represented_tick", t.represented_tick)
					.integer("session_epoch", t.session_epoch)
					.integer("replay_generation", t.replay_generation)
					.integer("render_serial", t.render_serial)
					.integer("request_serial", t.request_serial)
					.integer("tick_flip_index", t.tick_flip_index)
					.integer("sequence", t.sequence)
					.integer("fifo_address", t.fifo_address)
					.integer("fifo_generation", t.fifo_generation)
					.integer("gcm_context", t.gcm_context)
					.string("command", command_state_name(t.command))
					.boolean("flip_head_verified", t.flip_head_verified)
					.boolean("token_verified", t.verified())
					.boolean("token_live", t.live)
					.integer("guest_pitch", guest_pitch)
					.integer("capture_pitch", width * 4)
					.integer("format", format)
					.string("readback_fence", fence)
					.line());
			done[i] = true;
			finished = std::all_of(done.begin(), done.end(), [](bool d)
				{
					return d;
				});
		}
		catch (...)
		{
			close_target(i, "rejected", "capture_exception");
		}
	}
} // namespace pbd::frame_presentation
