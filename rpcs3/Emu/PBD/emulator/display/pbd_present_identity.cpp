#include "Emu/PBD/emulator/display/pbd_present_identity.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_fight_timing.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"
#include "Utilities/File.h"
#include "Utilities/StrFmt.h"

#include <filesystem>

namespace pbd::frame_presentation
{
	void mark_input(u32 counter) noexcept
	{
		input_counter.store(counter, std::memory_order_release);
	}

	bool queue_tags_enabled() noexcept
	{
#if defined(_WIN32) || defined(__linux__)
		static pbd::configuration::decoded_switch<bool> enabled;
		return enabled.get([](const auto& switches)
			{
				const auto value = switches.find_native("PBD_PRESENT_IDENTITY_QUEUE_TAG");
				return (value && pbd::env::is(value, "1")) || pbd::fight_timing::requested();
			});
#else
		return false;
#endif
	}

	void render_token_source::boundary(u32 counter, u32 segment, bool live, u32 represented_tick, u64 session_epoch, u32 scene) noexcept
	{
		std::lock_guard lock(mutex);
		if (session_epoch != epoch)
		{
			epoch = session_epoch;
			render_serial = request_serial = 0;
			replay_generation = 0;
			buffer_generations.fill(0);
			previous_live = true;
			current_segment = ~u32{0};
		}
		if (!live && previous_live)
			++replay_generation;
		previous_live = live;
		flips_since_boundary = 0;
		if (segment != current_segment && live)
		{
			current_segment = segment;
			segment_start = represented_tick;
		}
		current = {};
		current.segment_offset = represented_tick - segment_start;
		current.session_epoch = session_epoch;
		current.represented_tick = represented_tick;
		current.replay_generation = replay_generation;
		current.token_segment = segment;
		current.token_counter = counter;
		current.context = live ? (u64{segment} << 32) | counter : frame_tag_queue::invalid;
		current.boundary = represented_tick;
		current.scene = scene;
		current.live = live;
		have_boundary = true;
	}

	frame_tag_queue::record render_token_source::register_flip(u32 caller_thread, bool owner, u32 buffer, u32 entry_current, u32 begin, u32 end, u32 context,
		u32 callback) noexcept
	{
		std::lock_guard lock(mutex);
		// The one-JUMP segment-switch model holds for the title's own callback only: a different callback is a fault.
		if (callback && !first_callback)
			first_callback = callback;
		else if (callback && callback != first_callback)
			frame_tags.fault();
		frame_tag_queue::record identity = have_boundary && owner ? current : frame_tag_queue::record{};
		identity.caller_thread = caller_thread;
		identity.buffer = buffer;
		identity.entry_current = entry_current;
		identity.gcm_context = context;
		identity.gcm_callback = callback;
		identity.gcm_begin = begin;
		identity.gcm_end = end;
		identity.tick_flip_index = flips_since_boundary++;
		identity.render_serial = ++render_serial;
		identity.request_serial = ++request_serial;
		if (buffer < buffer_generations.size())
			identity.buffer_generation = ++buffer_generations[buffer];
		const auto recorded = frame_tags.push_record(buffer, identity.context, identity.boundary, identity.live, &identity);
		if (recorded.live && recorded.accepted && pbd::fight_timing::requested())
			pbd::fight_timing::samples.produced(recorded.session_epoch, recorded.boundary);
		return recorded;
	}

	void mark_logical(u32 counter, u32 segment, bool live, u32 boundary, u32 scene) noexcept
	{
		logical_boundary.store(boundary, std::memory_order_release);
		logical_context.store(live ? (u64{segment} << 32) | counter : ~u64{0}, std::memory_order_release);
		render_tokens.boundary(counter, segment, live, boundary, static_cast<u64>(Emu.GetEmulationIdentifier()), scene);
	}

	tag_trace::tag_trace() noexcept
	{
		try
		{
#if defined(PBD_DIAGNOSTIC_BUILD) && (defined(_WIN32) || defined(__linux__))
			const auto requested = pbd::configuration::current().find_native("PBD_PRESENT_TAG_TRACE");
			if (!requested || !*requested)
				return;
			const std::filesystem::path path(requested);
			if (!path.is_absolute())
				return;
			if (!output.open(pbd::env::to_utf8(path), fs::write_new + fs::isfile))
				return;
			const std::string header = "{\"type\":\"header\",\"schema\":3,\"source\":\"fifo_command_render_token\"}\n";
			enabled = output.write(header.data(), header.size()) == header.size();
#endif
		}
		catch (...)
		{
			enabled = false;
		}
	}

	void tag_trace::write_locked(std::string text) noexcept
	{
		if (!enabled)
			return;
		text.insert(1, fmt::format("\"ordinal\":%u,", ++ordinal));
		if (output.write(text.data(), text.size()) != text.size())
			enabled = false;
	}

	tag_trace& tag_trace::get() noexcept
	{
		static tag_trace value;
		return value;
	}

	bool tag_trace::active() const noexcept
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		return enabled.load(std::memory_order_relaxed);
#else
		return false;
#endif
	}

	void tag_trace::produce(const frame_tag_queue::record& tag, u32 caller_thread, u32 owner_thread,
		u32 gcm_begin, u32 gcm_end, u32 gcm_current, u32 rsx_get, u32 rsx_put) noexcept
	{
		if (!active())
			return;
		std::lock_guard lock(mutex);
		const bool nested = active_sequences.contains(caller_thread);
		active_sequences[caller_thread] = tag.sequence;
		// Every row reads the clock before its JSON is built: steady_ns is the time of the event, not of the write.
		const u64 steady_ns = pbd::steady_ns();
		write_locked(pbd::json::object_writer{}
				.string("type", "produce")
				.integer("sequence", tag.sequence)
				.boolean("association_fault", nested)
				.boolean("accepted", tag.accepted)
				.integer("buffer", tag.buffer)
				.integer("boundary", tag.boundary)
				.boolean("live", tag.live)
				.boolean("context_valid", tag.context != frame_tag_queue::invalid)
				.integer("segment", tag.token_segment)
				.integer("counter", tag.token_counter)
				.integer("session_epoch", tag.session_epoch)
				.integer("represented_tick", tag.represented_tick)
				.integer("replay_generation", tag.replay_generation)
				.integer("render_serial", tag.render_serial)
				.integer("fifo_address", tag.fifo_address)
				.integer("buffer_generation", tag.buffer_generation)
				.integer("request_serial", tag.request_serial)
				.integer("caller_thread", caller_thread)
				.integer("owner_thread", owner_thread)
				.boolean("caller_is_owner", caller_thread == owner_thread)
				.integer("gcm_begin", gcm_begin)
				.integer("gcm_end", gcm_end)
				.integer("gcm_current", gcm_current)
				.integer("rsx_get", rsx_get)
				.integer("rsx_put", rsx_put)
				.integer("steady_ns", steady_ns)
				.line());
	}

	void tag_trace::token_state(const char* state, const frame_tag_queue::record& tag, u64 guest_flip,
		const char* disposition, u32 width, u32 height, u32 guest_pitch,
		u32 capture_pitch, u32 format, const char* fence) noexcept
	{
		if (!active())
			return;
		std::lock_guard lock(mutex);
		const u64 steady_ns = pbd::steady_ns();
		write_locked(pbd::json::object_writer{}
				.string("type", "token_state")
				.string("state", state)
				.string("disposition", disposition)
				.integer("sequence", tag.sequence)
				.boolean("accepted", tag.accepted)
				.integer("buffer", tag.buffer)
				.integer("session_epoch", tag.session_epoch)
				.integer("segment", tag.token_segment)
				.integer("counter", tag.token_counter)
				.boolean("live", tag.live)
				.integer("represented_tick", tag.represented_tick)
				.integer("replay_generation", tag.replay_generation)
				.integer("render_serial", tag.render_serial)
				.integer("tick_flip_index", tag.tick_flip_index)
				.integer("fifo_address", tag.fifo_address)
				.integer("entry_current", tag.entry_current)
				.integer("gcm_context", tag.gcm_context)
				.integer("chain_words", tag.chain_words)
				.integer("fifo_generation", tag.fifo_generation)
				.string("command", command_state_name(tag.command))
				.integer("flip_head_address", tag.flip_head_address)
				.boolean("flip_head_verified", tag.flip_head_verified)
				.boolean("verified", tag.verified())
				.integer("buffer_generation", tag.buffer_generation)
				.integer("request_serial", tag.request_serial)
				.integer("caller_thread", tag.caller_thread)
				.integer("guest_flip_index", guest_flip)
				.integer("width", width)
				.integer("height", height)
				.integer("guest_pitch", guest_pitch)
				.integer("capture_pitch", capture_pitch)
				.integer("format", format)
				.string("readback_fence", fence)
				.integer("steady_ns", steady_ns)
				.line());
	}

	void tag_trace::phase(const char* type, u32 caller_thread, u32 owner_thread, u32 boundary, u64 context,
		u32 gcm_begin, u32 gcm_end, u32 gcm_current, u32 rsx_get, u32 rsx_put) noexcept
	{
		if (!active())
			return;
		std::lock_guard lock(mutex);
		const auto found = active_sequences.find(caller_thread);
		const bool associated = found != active_sequences.end();
		const u64 sequence = associated ? found->second : 0;
		const u64 steady_ns = pbd::steady_ns();
		write_locked(pbd::json::object_writer{}
				.string("type", type)
				.integer("sequence", sequence)
				.boolean("association_fault", !associated)
				.integer("boundary", boundary)
				.boolean("context_valid", context != frame_tag_queue::invalid)
				.integer("segment", u32(context >> 32))
				.integer("counter", u32(context))
				.integer("caller_thread", caller_thread)
				.integer("owner_thread", owner_thread)
				.boolean("caller_is_owner", caller_thread == owner_thread)
				.integer("gcm_begin", gcm_begin)
				.integer("gcm_end", gcm_end)
				.integer("gcm_current", gcm_current)
				.integer("rsx_get", rsx_get)
				.integer("rsx_put", rsx_put)
				.integer("steady_ns", steady_ns)
				.line());
		if (std::string_view(type) == "present_end" && associated)
			active_sequences.erase(found);
	}

	void tag_trace::consume(const frame_tag_queue::record& tag, u64 guest_flip, bool skipped, bool replay_withhold, u32 withhold_left,
		u32 rsx_get, u32 rsx_put) noexcept
	{
		if (!active())
			return;
		std::lock_guard lock(mutex);
		const u64 steady_ns = pbd::steady_ns();
		write_locked(pbd::json::object_writer{}
				.string("type", "consume")
				.integer("sequence", tag.sequence)
				.boolean("accepted", tag.accepted)
				.integer("buffer", tag.buffer)
				.integer("boundary", tag.boundary)
				.boolean("live", tag.live)
				.boolean("context_valid", tag.context != frame_tag_queue::invalid)
				.integer("segment", u32(tag.context >> 32))
				.integer("counter", u32(tag.context))
				.integer("guest_flip_index", guest_flip)
				.boolean("skipped", skipped)
				.boolean("replay_withhold", replay_withhold)
				.integer("withhold_left", withhold_left)
				.integer("rsx_get", rsx_get)
				.integer("rsx_put", rsx_put)
				.integer("steady_ns", steady_ns)
				.line());
	}

	void tag_trace::present(u64 context, u64 guest_flip, u32 buffer, u64 sequence, u32 boundary, bool live) noexcept
	{
		if (!active())
			return;
		std::lock_guard lock(mutex);
		const u64 steady_ns = pbd::steady_ns();
		write_locked(pbd::json::object_writer{}
				.string("type", "present")
				.integer("sequence", sequence)
				.integer("buffer", buffer)
				.integer("boundary", boundary)
				.boolean("live", live)
				.boolean("context_valid", context != frame_tag_queue::invalid)
				.integer("segment", u32(context >> 32))
				.integer("counter", u32(context))
				.integer("guest_flip_index", guest_flip)
				.integer("steady_ns", steady_ns)
				.line());
	}
} // namespace pbd::frame_presentation
