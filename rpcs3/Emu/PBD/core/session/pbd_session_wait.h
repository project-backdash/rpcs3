#pragma once

// Host wait state for the start, input, exit and scene barriers, drawn by the overlay. After leave_after a two-second
// Circle hold ends the wait; these reads never reach guest input.

#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::session_wait
{
	// A shorter wait is ordinary lockstep pacing (a frame or two) and draws nothing.
	inline constexpr std::chrono::milliseconds show_after{500};
	inline constexpr std::uint32_t leave_after_seconds = 30;
	inline constexpr std::chrono::seconds leave_after{leave_after_seconds};
	// In a fight, while the other PC still answers: its game stands still, and nothing there is loading or reconnecting.
	inline constexpr std::chrono::seconds fight_leave_after{10};
	inline constexpr std::chrono::milliseconds leave_hold{2000};
	inline constexpr std::size_t name_limit = 32;
	inline constexpr std::uint16_t leave_button = pad_bits::circle;

	// Loading and recovery share the same deliberate Leave action.
	enum class leave_kind : std::uint8_t
	{
		none,
		set,
		session
	};

	// The session's owner thread and the peer receiver write the wait; the overlay reads it on the render thread and the
	// window's input writes how long Leave is held.
	struct wait_state
	{
		std::atomic<bool> showing{false};
		std::atomic<bool> recovering{false};
		// The match's standby waits for this PC's controller before the match starts (it holds the start until one is
		// connected or the wait times out): the overlay asks for one.
		std::atomic<bool> controller_wanted{false};
		// The shown wait's whole seconds and the Leave it offers once it has lasted leave_after. Both are written before
		// showing is raised, so the modal's first frame already has them.
		std::atomic<std::uint32_t> seconds{0};
		std::atomic<leave_kind> leave{leave_kind::none};
		// The wait after which Leave opens.
		std::atomic<std::uint32_t> opens_after{leave_after_seconds};
		std::atomic<std::uint32_t> leave_held_ms{0};
	};
	namespace detail
	{
		inline wait_state shared;
	}

	inline std::atomic<bool>& showing() noexcept
	{
		return detail::shared.showing;
	}
	inline std::atomic<bool>& recovering() noexcept
	{
		return detail::shared.recovering;
	}
	inline std::atomic<bool>& controller_wanted() noexcept
	{
		return detail::shared.controller_wanted;
	}
	inline std::atomic<std::uint32_t>& seconds() noexcept
	{
		return detail::shared.seconds;
	}
	inline std::atomic<leave_kind>& leave() noexcept
	{
		return detail::shared.leave;
	}
	inline std::atomic<std::uint32_t>& opens_after() noexcept
	{
		return detail::shared.opens_after;
	}
	inline std::atomic<std::uint32_t>& leave_held_ms() noexcept
	{
		return detail::shared.leave_held_ms;
	}

	inline bool leave_open(std::uint32_t waited_seconds, leave_kind kind, std::uint32_t after = leave_after_seconds) noexcept
	{
		return kind != leave_kind::none && waited_seconds >= after;
	}

	// A hold starts only after Circle is released on or after the offer. Every release cancels the partial hold.
	struct leave_read
	{
		bool offered = false, chosen = false, released = false;
		std::optional<std::chrono::milliseconds> held_from;
		std::uint32_t held_ms = 0;
	};

	leave_read read_leave(std::chrono::milliseconds waited, leave_kind kind, std::uint16_t pad, leave_read previous,
		std::chrono::seconds after = leave_after) noexcept;

	// How long this game has been held for the other PC's inputs without playing on. One input lets one frame run and the
	// next hold begin, so holds count together until `frames` boundaries pass with less than `playing` of holding, or without
	// a wait at all.
	class input_stall
	{
		std::uint32_t m_from = 0;   // the boundary the present run of frames began at
		std::uint32_t m_latest = 0; // the latest boundary that waited
		std::chrono::nanoseconds m_held{}, m_before{};

	public:
		static constexpr std::uint32_t frames = 30;
		static constexpr std::chrono::seconds playing{1}, show_after{5};
		// A frame held shorter than this shows no panel, so a game that is only slow keeps its picture.
		static constexpr std::chrono::milliseconds show_frame{100};
		// A Leave held across consecutive waits that actually sampled the button.
		leave_read leave;

		// The time held before the wait at `boundary` begins.
		std::chrono::nanoseconds enter(std::uint32_t boundary) noexcept
		{
			const bool played_on = boundary - m_latest >= frames;
			m_latest = boundary;
			if (played_on || boundary - m_from >= frames)
			{
				if (played_on || m_held - m_before < playing)
				{
					m_held = {};
					leave = {};
				}
				m_from = boundary;
				m_before = m_held;
			}
			return m_held;
		}
		void add(std::chrono::nanoseconds held, leave_read observed = {}) noexcept
		{
			m_held += held;
			// A hidden frame can contain a release. Only the stall clock spans an unobserved frame.
			leave = observed;
		}
		static constexpr bool shows(std::chrono::nanoseconds frame, std::chrono::nanoseconds total) noexcept
		{
			return frame >= show_frame && total >= show_after;
		}
	};

	// Trim surrounding spaces and mark a cut at name_limit with dots. Invalid UTF-8 or a control character
	// gives an empty name, which shows the generic line.
	std::string clean_name(std::string_view raw);

	// "0:12", "1:05", "12:00".
	std::string elapsed(std::uint32_t waited_seconds);

	// The wait's headline in the display face: WAITING FOR KOI (the name's printable ASCII upper case, which the face draws),
	// WAITING FOR YOUR OPPONENT without a fully drawable name, or RECONNECTING.
	std::string title(std::string_view name, bool reconnecting = recovering().load(std::memory_order_acquire));

	// The controller notice: the headline, and the line under it (the standby holds the match's start for the controller).
	inline constexpr std::string_view controller_title = "CONNECT A CONTROLLER", controller_line = "The match waits for you.";

	// The way out once Leave opens, with {circle} drawn as the pad's Circle glyph. A lobby set's leave sends the peer_wait
	// reason, which the lobby ends with no result and never counts against the player who left.
	inline std::string_view leave_prompt(leave_kind kind) noexcept
	{
		return kind == leave_kind::set ? "{circle} Hold to leave \xC2\xB7 no penalty" : "{circle} Hold to leave";
	}

	// The other player's name from PBD_PEER_NAME.
	const std::string& peer_name();

	// Whether a two-PC session needs the wait notices: one configured at launch or a game held ready for one.
	inline bool requested() noexcept
	{
		return pbd::session_mode::has_peer_role() || pbd::session_mode::match_standby();
	}
} // namespace pbd::session_wait
