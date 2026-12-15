#pragma once

#include "Emu/PBD/core/practice/pbd_movement_recovery.h"

namespace pbd::practice::movement
{
	// How a wavedash ends when it flows into an action: Crouch Dash, Forward or Back, each a different input tail
	// before the take.
	enum class wavedash_end : std::uint8_t
	{
		crouch_dash,
		forward,
		back
	};
	inline constexpr std::uint32_t wavedash_end_count = 3;
	inline constexpr const char* wavedash_end_name(wavedash_end end) noexcept
	{
		return end == wavedash_end::forward ? "Forward" : end == wavedash_end::back ? "Back" :
		                                                                              "Crouch Dash";
	}

	inline constexpr std::uint16_t direction_bits = pad_up | pad_right | pad_down | pad_left;
	// Whether `next` presses a direction `held` already holds. On consecutive frames the two are one held input, not two
	// presses: a sidestep's u into a take's u+4 is a jump, the Wavedash End's f into f+3 a single f.
	inline constexpr bool joins(std::uint16_t held, std::uint16_t next) noexcept
	{
		return (held & next & direction_bits) != 0;
	}
	// Whether a take's first input holds down with the movement's direction; then the hand-over puts no neutral between
	// them, so the game reads the recorded command and not a crouch dash attack.
	inline constexpr bool rolls_into(std::uint16_t way, std::uint16_t next) noexcept
	{
		return (next & pad_down) && (next & way & (forward | back));
	}

	// How a dash loop ends when it flows into an action: straight into the move, or after enough neutral that the game
	// reads no double tap.
	enum class dash_end : std::uint8_t
	{
		into_move,
		stop_first
	};
	inline constexpr std::uint32_t dash_end_count = 2;
	inline constexpr std::uint32_t dash_stop_neutral_frames = action_lead_neutral_frames;
	inline constexpr const char* dash_end_name(dash_end end) noexcept
	{
		return end == dash_end::stop_first ? "Stop First" : "Into Move";
	}

	// How the action starts after a hand-over: the movement's lead-in, any neutral that keeps inputs from joining, then
	// the take from its first input.
	struct flow_plan
	{
		std::uint32_t at = 0;
		std::uint32_t neutral_frames = 0;
		std::uint16_t lead_word = 0;
		std::uint32_t lead_frames = 0;
		std::uint32_t release_frames = 0;
		std::uint32_t first = 0;

		std::uint32_t frames() const noexcept
		{
			return neutral_frames + lead_frames + release_frames;
		}
		// Frame `index` of the lead-in, opponent-relative.
		std::uint16_t word(std::uint32_t index) const noexcept
		{
			return index >= neutral_frames && index < neutral_frames + lead_frames ? lead_word : std::uint16_t{0};
		}
	};
	// A release takes the last frame of the tap or of the Wavedash End's forward / back, so the take still starts on the
	// frame it would have; a one-frame End has none to give up, so its release is added and the take starts a frame later.
	inline flow_plan plan_flow(const input_sequence& movement, std::span<const std::uint16_t> take, screen_side side,
		wavedash_end end = wavedash_end::crouch_dash, dash_end dash = dash_end::into_move) noexcept
	{
		flow_plan plan;
		plan.at = movement.flow_at;
		while (plan.first < take.size() && take[plan.first] == 0)
			++plan.first;
		const std::uint16_t first = plan.first < take.size() ? take[plan.first] : std::uint16_t{0};
		if (movement.tap && plan.at > 1 && joins(sequence_word(movement, movement.frames[plan.at - 1], side), play_word(first, side)))
		{
			--plan.at;
			plan.release_frames = 1;
		}
		if (movement.dash_way)
		{
			if (dash == dash_end::stop_first)
				plan.neutral_frames = dash_stop_neutral_frames;
			else if (rolls_into(movement.dash_way, first))
				while (plan.at > movement.loop_start + 1 && movement.frames[plan.at - 1] == 0)
					--plan.at;
			return plan;
		}
		plan.neutral_frames = movement.flow_neutral_frames;
		if (!plan.neutral_frames || end == wavedash_end::crouch_dash)
			return plan;
		plan.lead_word = end == wavedash_end::forward ? forward : back;
		plan.lead_frames = movement.flow_return_frames;
		if (joins(plan.lead_word, first) && !rolls_into(plan.lead_word, first))
		{
			if (plan.lead_frames > 1)
				--plan.lead_frames;
			plan.release_frames = 1;
		}
		return plan;
	}

	// Whether the dummy is back after a contact: the rest reading shows it back on a stance after leaving rest; a
	// reading that never left rest waits recovery_min_frames.
	inline bool back_at_rest(std::optional<bool> rest, bool left, std::uint32_t waited) noexcept
	{
		return rest.value_or(false) && (left || waited >= recovery_min_frames);
	}

	// The game's Dummy Action values: 0 Standing ... 9 Quick Roll Back, 10 Controller, which takes the dummy's input from its
	// port.
	inline constexpr std::uint32_t dummy_action_standing = 0, dummy_action_controller = 10;
	// The Dummy Action that drives the dummy while playback hands it to the game to get up (movement_pause): the player's
	// own, or Standing in place of Controller, whose neutral port word would leave the dummy lying.
	inline constexpr std::uint32_t getup_action(std::uint32_t chosen) noexcept
	{
		return chosen == dummy_action_controller ? dummy_action_standing : chosen;
	}

	// During recovery playback hands the dummy back to the game's Dummy Action, which can get it up; a new hit restarts
	// the bounded wait.
	struct movement_pause
	{
		bool active = false;
		// The reading showed the dummy away from rest since the last hit.
		bool left = false;
		// The pause ended at its cap on the frame just observed, not on a rest reading. A recovery gate the pause held to the
		// gate's own cap is then no sign of a wrong reading.
		bool capped = false;
		std::uint32_t waited = 0;

		// One frame that really ran: whether the dummy's health dropped on it and the rest reading after it.
		void observe(bool hit, std::optional<bool> rest) noexcept
		{
			capped = false;
			if (hit)
			{
				active = true;
				left = rest == false;
				waited = 0;
				return;
			}
			if (!active)
				return;
			++waited;
			left = left || rest == false;
			if (back_at_rest(rest, left, waited))
				active = false;
			else if (waited >= settle_cap_frames)
			{
				active = false;
				capped = true;
			}
		}
		void reset() noexcept
		{
			*this = {};
		}
	};

	// Offense's Action After a Hit or Block = Movement: how long the movement plays after each contact before the dummy
	// goes back to the game's Dummy Action (the loop still finishes the pass it is in).
	inline constexpr std::uint32_t after_contact_frames = 60;
	// The interval of that gap: a one-shot plays its motion once, at once.
	inline std::uint32_t after_contact_wait(const input_sequence& movement) noexcept
	{
		return movement.once ? static_cast<std::uint32_t>(movement.frames.size()) : after_contact_frames;
	}

	// Watches the dummy while the stock Dummy Action drives it: hits and blocks are contacts, and the movement starts
	// on the first frame it can act and faces P1. A contact not recovered within settle_cap_frames is dropped.
	struct contact_tracker
	{
		enum class event : std::uint8_t
		{
			none,
			contact,
			ready,
			dropped
		};
		bool pending = false;
		bool series_hit = false;
		// The reading showed the dummy away from rest during the series.
		bool left = false;
		std::uint32_t waited = 0;
		std::optional<bool> previous_rest;

		// One frame that ran: health drop, rest reading, facing and the game's free-next reading. Returns contact,
		// ready or dropped.
		event observe(bool hit, std::optional<bool> rest, facing now, bool contacted = false, bool free_next = false) noexcept
		{
			const bool left_rest = previous_rest == true && rest == false;
			previous_rest = rest;
			if (hit || left_rest || contacted)
			{
				const bool first = !pending;
				series_hit = (!first && series_hit) || hit;
				left = (!first && left) || rest == false;
				pending = true;
				waited = 0;
				return first ? event::contact : event::none;
			}
			if (!pending)
				return event::none;
			++waited;
			left = left || rest == false;
			const bool recovered = free_next || (rest ? back_at_rest(rest, left, waited) : waited >= settle_fallback_frames);
			if (recovered && !faces_away(now))
			{
				pending = false;
				return event::ready;
			}
			if (waited >= settle_cap_frames)
			{
				pending = false;
				return event::dropped;
			}
			return event::none;
		}
	};

} // namespace pbd::practice::movement
