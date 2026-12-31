#pragma once

#include "Emu/PBD/core/display/pbd_live_stats_state.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace pbd::live_stats
{
	struct snapshot
	{
		std::uint32_t generation = 0;
#define PBD_LIVE_VALUE(type, name, initial) type name = initial;
#include "Emu/PBD/core/display/pbd_live_stats_values.inc"
#undef PBD_LIVE_VALUE
	};

	// One relaxed load per value.
	snapshot load(const block& b = stats) noexcept;

	// ---- The switch: decided once for each start, shared by the session (publish) and the overlay (show) ----

	enum class note : std::uint8_t
	{
		none,      // unset, empty or "0": off, no log line
		on,        // "1": on
		bad_value, // any other value: off, one warning
		refused,   // a frame capture variable is set: off, one warning naming it
	};

	struct decision
	{
		note why = note::none;
		const char* variable = nullptr; // the variable a refusal names
		bool compact = false;
		constexpr bool show() const noexcept
		{
			return why == note::on;
		}
	};

	// What the decision reads from the process environment.
	struct environment
	{
		std::string_view overlay; // the switch ("" = unset or empty; a value that is not short printable ASCII reads "?")
#ifdef PBD_DIAGNOSTIC_BUILD
		bool queue_tag = false;        // PBD_PRESENT_IDENTITY_QUEUE_TAG == "1" (pbd::frame_presentation::queue_tags_enabled())
		bool identity_counter = false; // PBD_PRESENT_IDENTITY_COUNTER non-empty: counter-selected identity capture
		bool identity_segment = false; // PBD_PRESENT_IDENTITY_SEGMENT non-empty
		bool identity_anytime = false; // PBD_PRESENT_IDENTITY_ANYTIME == "1": presented-frame check inside a correction window
		bool target_offsets = false;   // PBD_PRESENT_TARGET_OFFSETS non-empty: target capture
		bool target_segment = false;   // PBD_PRESENT_TARGET_SEGMENT non-empty
#endif
	};

	// The frame capture switch this start sets, or null. It turns the overlays fed by the stats block off, so a captured frame
	// carries none of their host work. Ordinary sessions set PBD_PRESENT_OUTPUT and PBD_PRESENT_IDENTITY_FLIP, so those two do
	// not count.
	constexpr const char* capture_switch([[maybe_unused]] const environment& e) noexcept
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		if (e.queue_tag)
			return "PBD_PRESENT_IDENTITY_QUEUE_TAG";
		if (e.target_offsets)
			return "PBD_PRESENT_TARGET_OFFSETS";
		if (e.target_segment)
			return "PBD_PRESENT_TARGET_SEGMENT";
		if (e.identity_counter)
			return "PBD_PRESENT_IDENTITY_COUNTER";
		if (e.identity_segment)
			return "PBD_PRESENT_IDENTITY_SEGMENT";
		if (e.identity_anytime)
			return "PBD_PRESENT_IDENTITY_ANYTIME";
#endif
		return nullptr;
	}

	constexpr decision decide(const environment& e) noexcept
	{
		if (e.overlay.empty() || e.overlay == "0")
			return {};
		if (e.overlay != "1")
			return {note::bad_value};
		if (const char* capture = capture_switch(e))
			return {note::refused, capture};
		return {note::on};
	}

	constexpr decision decide_for_set(environment e, bool set) noexcept
	{
		if (!set || (!e.overlay.empty() && e.overlay != "0"))
			return decide(e);
		// A player can hide detailed statistics while still seeing both delays.
		// Reuse the frame-capture exclusions even when the detailed overlay is off.
		e.overlay = "1";
		auto result = decide(e);
		result.compact = result.show();
		return result;
	}

	// The reason in the caller's "PBD_NET_OVERLAY off (...)" line. The caller appends `variable`, which only a refusal names.
	constexpr const char* describe(note why) noexcept
	{
		switch (why)
		{
		case note::bad_value: return "not 0 or 1";
		case note::refused: return "refused while frames are captured: ";
		default: return "";
		}
	}

	// The net overlay's switch (PBD_NET_OVERLAY=1), decided for this start's switches by whichever side asks first.
	const decision& net_decision() noexcept;
	bool frames_captured() noexcept;

	// The session publishes when an overlay reads the block: the status line, or the HUD of a replay viewer, which shows the
	// leave countdown whether or not the status line is on.
	bool publishing(bool replay_viewer) noexcept;

	// Connection quality bars: 4 green, 3 or 2 orange, 1 red.
	constexpr std::uint32_t net_bars(std::uint32_t rtt_ms, std::uint32_t jitter_ms, std::uint32_t loss_permille) noexcept
	{
		if (rtt_ms <= 90 && jitter_ms <= 12 && loss_permille <= 10)
			return 4;
		if (rtt_ms <= 150 && jitter_ms <= 25 && loss_permille <= 30)
			return 3;
		if (rtt_ms <= 220 && jitter_ms <= 40 && loss_permille <= 60)
			return 2;
		return 1;
	}

	std::uint32_t net_bars(const snapshot& s) noexcept;

	// Leave prompt: shown instead of the net line while Select is held, anywhere in a session. The hold that ends the session
	// lasts leave_hold_total_ms.
	inline constexpr std::uint32_t leave_hold_total_ms = 2000;

	// Start + Select held on a pad read by time. (A session's own input counts the same hold in samples.)
	class leave_hold
	{
		std::optional<std::chrono::steady_clock::time_point> m_from;
		std::size_t m_device = 0;

	public:
		struct reading
		{
			bool select = false;
			std::uint32_t ms = 0; // stops at leave_hold_total_ms
			bool done = false;
		};
		reading read(std::uint16_t pad, std::chrono::steady_clock::time_point now) noexcept;
		// Several devices read at once: one of them has to hold both buttons the whole time.
		reading read(std::span<const std::uint16_t> pads, std::chrono::steady_clock::time_point now) noexcept;
	};

	std::string delay_text(const snapshot& s);
	std::string net_text(const snapshot& s);
} // namespace pbd::live_stats
