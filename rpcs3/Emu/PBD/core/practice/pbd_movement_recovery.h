#pragma once

#include "Emu/PBD/core/practice/pbd_movement_presets.h"

namespace pbd::practice::movement
{
	// Recovery gates keep the dummy neutral until it can act and is back at rest, so a command never starts inside a
	// recovery; both are capped so the cycle never stops.
	inline constexpr std::uint32_t settle_cap_frames = 180;
	// Without a usable resting-stance reading the recovery gate waits this long instead, about a typical move's recovery.
	inline constexpr std::uint32_t settle_fallback_frames = 40;
	// A fresh input reaches the fighter's move a few frames late, so a recovery is never judged over before this.
	inline constexpr std::uint32_t recovery_min_frames = 4;
	// Neutral frames before an action so a movement's last input cannot join its first into one command; a flowing
	// hand-over skips them.
	inline constexpr std::uint32_t action_lead_neutral_frames = 10;
	// Without a usable reading, a run of neutral frames this long before an action stands in for the dummy settling.
	inline constexpr std::uint32_t ready_fallback_neutral_frames = 30;

	enum class settle : std::uint8_t
	{
		waiting,
		actionable,
		unconfirmed,
		fallback,
		capped,
		skipped
	};

	const char* settle_text(settle value) noexcept;

	// `rest`: whether the dummy is in a resting stance now (nullopt: no usable reading). `waited`: neutral frames already
	// given in this gate. `moved`: the dummy was seen out of its resting stance since the action started.
	settle recovery_verdict(std::optional<bool> rest, std::uint32_t waited, bool moved) noexcept;

	// `neutral`: the consecutive neutral frames the dummy has had, the end of the gap before this gate included.
	settle ready_verdict(std::optional<bool> rest, std::uint32_t waited, std::uint32_t neutral) noexcept;

	// The dummy must face its opponent before an action, since a back-turned fighter plays different moves; a dummy
	// facing away at rest is turned with forward taps.
	inline constexpr float facing_limit_degrees = 30.f;
	// From this on the game gives the back-turned version of a move (a broken throw leaves the dummy at about 103 degrees).
	inline constexpr float backturned_degrees = 90.f;
	enum class facing : std::uint8_t
	{
		unknown,
		toward,
		turned,
		backturned
	};

	const char* facing_text(facing value) noexcept;

	// The fighter's 16-bit facing as a yaw in radians.
	float facing16_yaw(std::int16_t value) noexcept;

	// The angle in degrees (0..180) between a fighter's yaw and the direction from it to its opponent, both on the floor
	// plane (world x, z). Nothing when a value is not finite or the two stand on the same spot.
	std::optional<float> facing_error_degrees(float yaw, float x, float z, float opponent_x, float opponent_z) noexcept;
	facing facing_verdict(std::optional<float> error_degrees) noexcept;
	bool faces_away(facing value) noexcept;

	// A gate's verdict with facing: wait until facing or the cap; at the cap a backturned dummy's action is skipped.
	settle with_facing(settle verdict, facing value, std::uint32_t waited) noexcept;

	// A dummy facing away at rest is turned with short forward taps, each followed by a settle long enough that it
	// never reads as a dash; new taps start only below the gate's cap.
	inline constexpr std::uint32_t turn_tap_frames = 2, turn_settle_frames = 16;
	inline constexpr std::uint32_t turn_cycle_frames = turn_tap_frames + turn_settle_frames;
	static_assert(turn_settle_frames > action_lead_neutral_frames, "a turn tap must stay apart from the action's first input");

	struct turn_around
	{
		// Frames given since this gate's first tap; 0 when no turn has started.
		std::uint32_t frames = 0;

		// Whether this frame belongs to the turn: a tap is settling, or the dummy faces away and `may_start` lets a new tap
		// begin.
		bool active(facing now, bool may_start) const noexcept
		{
			return frames % turn_cycle_frames != 0 || (may_start && faces_away(now));
		}
		// Whether this frame starts a tap (for the log).
		bool tap_starts() const noexcept
		{
			return frames % turn_cycle_frames == 0;
		}
		// This frame's opponent-relative word: forward during the tap, neutral while it settles.
		std::uint16_t next() noexcept;
		std::uint32_t taps() const noexcept
		{
			return (frames + turn_cycle_frames - 1) / turn_cycle_frames;
		}
		void reset() noexcept
		{
			frames = 0;
		}
	};

	// Whether a gap's movement may hand straight over to the next action: not while the dummy faces away, and not after
	// an unread hit, where it may still be in hitstun.
	bool may_flow(const input_sequence& movement, bool action_follows, facing now, bool unread_hit = false) noexcept;
} // namespace pbd::practice::movement
