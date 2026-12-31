#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <array>
#include <cstdint>
#include <optional>

// Character and stage countdowns count selection boundaries from origins both peers share, so a stall pauses both.
// Timeout presses enter only the local frozen input stream, so the other player, replays and spectators run the same presses.
namespace pbd::select_timer
{
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;

	inline constexpr u32 boundaries_per_second = 60;
	inline constexpr u32 max_seconds = 600;
	using pad_bits::cross, pad_bits::directions;
	// The character state's costume buttons: the four face buttons and the fifth costume's Start.
	inline constexpr u16 costume_buttons = pad_bits::face | pad_bits::start;
	// L1 in a VS character state starts an asynchronous load of the PC's own save into that side's slot. Each PC would
	// load its own save, so no select word carries it.
	inline constexpr u16 save_load = pad_bits::l1;
	// Six samples held, eighteen released give each confirmation a fresh edge.
	inline constexpr u32 press_samples = 6, cadence_samples = 24;
	// Minimum guard for a press to reach the select and the changed state to become visible.
	inline constexpr u32 confirm_flight_samples = 12;
	inline constexpr u32 even_handicap = 100;
	// Vary the roulette stop delay within the configured stage duration rather than follow a fixed selection timing.
	inline constexpr u32 random_stop_span = 3 * boundaries_per_second;

	// The select record's state byte in VS mode.
	inline constexpr u32 state_character = 3, state_handicap = 9, state_stage = 13;
	// Waiting for the other player, stage or load.
	bool waiting_state(u32 state);

	// Read both select records at each local sample so peers observe the same selection state.
	struct view
	{
		bool verified = false; // every field below was read
		bool vs_mode = false;  // VS mode 4, nothing pending, grid mode 1
		u32 scene = 0;
		std::array<u32, 2> state{};
		std::array<u32, 2> handicap{even_handicap, even_handicap};
		bool stage_open = false; // a record is in the stage state
		u32 stage_owner = 0;     // the shared work object's stage owner (a role) while one is
	};

	enum class phase : std::uint8_t
	{
		waiting,
		character,
		stage,
		finished
	};

	// What a countdown band shows. Display only: nothing here decides input.
	struct band
	{
		phase current = phase::waiting;
		u32 seconds = 0;                // whole seconds left in the current countdown
		u32 frames = 0, total = 0;      // boundaries left in it, and its full length, for a draining bar
		u32 stage_owner = 0;            // the role that picks the stage
		std::array<bool, 2> choosing{}; // per role: still in the character or handicap state
		bool random_stage = false;      // this game's stage countdown starts at zero (Rematch with random stage)
		std::optional<u32> chooser;     // a repick: the only role that picks a fighter; the other keeps its fighter and the stage stays
	};

	class timer
	{
		u32 character_frames = 0, stage_frames = 0, role = 0;
		bool armed = false, done = false, sampled = false, random_stage_ = false;
		std::optional<u32> character_from, stage_from;
		// Origin of the local handicap confirmation cadence.
		std::optional<u32> handicap_from;
		// Timeout presses wait for the last handicap confirmation to reach the game.
		std::optional<u32> confirmation_from, flight_from;
		// The last press at the character countdown's zero.
		std::optional<u32> zero_from;
		u32 owner = 0, last_source = 0, flight_samples = confirm_flight_samples;
		// Bound the caller's random draw once the local role is known to own the stage.
		u32 stop_draw = 0, stop_span = 1, stop_delay = 0;
		// A repick (begin_repick): the role that picks again. Absent in every other selection.
		std::optional<u32> chooser_;
		u16 last_word = 0;
		u16 withheld = 0;
		const char* refusal_ = nullptr;

		static bool pressing(u32 source, u32 deadline);
		static u32 remaining(u32 source, u32 from, u32 frames);
		// Whether the cadence presses at `source`. The next press waits until `last` can have shown its effect, so a press
		// sent twice never reaches a later state.
		bool presses(u32 source, u32 from, std::optional<u32>& last) const;

		void observe_selection(u32 source, const view& now, u16 physical);

		// The handicap state is confirmed at full health without the player, once any earlier confirmation has reached the game.
		bool confirms_handicap(u32 source);

		u16 filter_sample(u32 source, const view& now, u16 word, u16 previous, bool fresh);

	public:
		// Arms a new fighter and stage selection. A random stage waits a host-drawn number of boundaries, then
		// confirms; the game's RNG is untouched.
		bool begin(u32 character_seconds, u32 stage_seconds, u32 local_role, bool random_stage = false, u32 random_stop_draw = 0);
		// Only the loser chooses a new fighter; pass the hidden-selection driver's input unchanged for the kept fighter and
		// stage. Run the chooser's character countdown and handicap confirmation, with no stage countdown.
		bool begin_repick(u32 character_seconds, u32 local_role, u32 chooser);
		bool random_stage() const
		{
			return random_stage_;
		}
		std::optional<u32> chooser() const
		{
			return chooser_;
		}
		// Armed and the battle has not started yet. Only then does the local sampling point need the native view.
		bool selecting() const
		{
			return armed && !done && !refusal_;
		}
		const char* refusal() const
		{
			return refusal_;
		}
		std::optional<u32> character_deadline() const
		{
			if (!character_from)
				return {};
			return *character_from + character_frames;
		}
		std::optional<u32> stage_deadline() const
		{
			if (!stage_from)
				return {};
			return *stage_from + stage_frames;
		}
		// The stage picker's first stop boundary includes the random roulette delay.
		std::optional<u32> stage_stop() const
		{
			if (!stage_from)
				return {};
			return *stage_from + stage_frames + stop_delay;
		}

		band status(u32 source, const view& now) const;

		// The caller freezes each source once; newer sources advance origins and held-button tracking.
		u16 sample(u32 source, const view& now, u16 word, u32 queued_ahead = 0);
	};

	// A plain Rematch clears the timer; recreate it when a later game returns to stock selection.
	inline bool arm_select(std::optional<timer>& clock, u32 character_seconds, u32 stage_seconds, u32 local_role, bool random_stage = false,
		u32 random_stop_draw = 0)
	{
		if (!clock)
			clock.emplace();
		return clock->begin(character_seconds, stage_seconds, local_role, random_stage, random_stop_draw);
	}
} // namespace pbd::select_timer
