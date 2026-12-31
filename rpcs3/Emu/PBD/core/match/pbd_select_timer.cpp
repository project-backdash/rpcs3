#include "Emu/PBD/core/match/pbd_select_timer.h"

#include <algorithm>

namespace pbd::select_timer
{
	bool waiting_state(u32 state)
	{
		switch (state)
		{
		case 0:
		case 1:
		case 4:
		case 5:
		case 6:
		case 8:
		case 10:
		case 11:
		case 12:
		case 14:
		case 15:
		case 21:
		case 22: return true;
		default: return false;
		}
	}

	bool timer::pressing(u32 source, u32 deadline)
	{
		return (source - deadline) % cadence_samples < press_samples;
	}

	u32 timer::remaining(u32 source, u32 from, u32 frames)
	{
		const u32 spent = source > from ? source - from : 0;
		return spent >= frames ? 0 : (frames - spent + boundaries_per_second - 1) / boundaries_per_second;
	}

	bool timer::presses(u32 source, u32 from, std::optional<u32>& last) const
	{
		const u32 window = source - (source - from) % cadence_samples;
		if (!pressing(source, from) || (last && window != *last && window < *last + flight_samples))
			return false;
		last = window;
		return true;
	}

	void timer::observe_selection(u32 source, const view& now, u16 physical)
	{
		if (!character_from)
		{
			character_from = source;
			withheld = static_cast<u16>(withheld | physical);
		}
		if (now.stage_open && !stage_from)
		{
			stage_from = source;
			owner = now.stage_owner;
			if (random_stage_ && owner == role)
				stop_delay = stop_draw % stop_span;
		}
		// Refuse selection if either handicap changes from full health.
		for (u32 r = 0; r < 2; ++r)
			if (now.state[r] == state_handicap && now.handicap[r] != even_handicap)
				refusal_ = "selection_handicap_changed";
	}

	bool timer::confirms_handicap(u32 source)
	{
		if (!handicap_from)
			handicap_from = source;
		const u32 window = source - (source - *handicap_from) % cadence_samples;
		return (!flight_from || window >= *flight_from + flight_samples) && presses(source, *handicap_from, confirmation_from);
	}

	u16 timer::filter_sample(u32 source, const view& now, u16 word, u16 previous, bool fresh)
	{
		const u16 physical = word;
		// Suppressed physical buttons must be released before they can produce another edge.
		const auto admit = [&](u16 out) -> u16
		{
			if (fresh)
				withheld = static_cast<u16>(withheld | (physical & ~out));
			return out;
		};
		// A confirmation can still reach the game without a full view. Guard its flight on the
		// next verified samples too, and require a suppressed direction to be released.
		if (!now.verified)
		{
			const u16 allowed = static_cast<u16>(word & ~(save_load | directions | withheld));
			if (fresh && (allowed & ~previous & costume_buttons))
				flight_from = source;
			return admit(allowed);
		}
		if (!now.vs_mode)
			return word;
		// Neutral samples before character select cannot leak into its first boundaries.
		// Once a selection has started, later scenes pass the input through.
		if (now.scene != supported_game::scene::character_select)
			return character_from ? word : admit(0);
		if (fresh)
			observe_selection(source, now, physical);
		if (refusal_)
			return static_cast<u16>(word & ~directions);
		const u32 own = now.state[role];
		// A repick's steered words (the kept player's, and the stage owner's in the stage state) are the driver's own.
		if (chooser_ && (*chooser_ != role || own == state_stage))
			return word;
		const u16 open = static_cast<u16>(physical & ~withheld);
		if (own == state_handicap)
			return admit(confirms_handicap(source) ? cross : u16{0});
		if (fresh)
			handicap_from.reset();
		// Cross confirms the highlighted fighter or stage, or stops the stage roulette.
		const bool stage_state = own == state_stage, choosing = own == state_character;
		const bool stage_pick = stage_state && now.stage_owner == role;
		const auto deadline = stage_pick ? stage_stop() : choosing ? character_deadline() :
		                                                             std::nullopt;
		const bool forced = deadline && source >= *deadline;
		// Keep physical input from stopping the random roulette or opening a stage list.
		const bool spinning = random_stage_ && stage_pick && !forced;
		// A second press could replace the queued costume's slot or reach the next state of the select.
		const u16 late = choosing && flight_from && source < *flight_from + flight_samples ? static_cast<u16>(open & ~previous) : u16{0};
		// Only accepted costume presses extend the flight window; withheld input cannot postpone a timeout.
		if (fresh && !forced && !spinning && (stage_state || choosing) && (open & ~late & ~previous & costume_buttons))
			flight_from = source;
		const bool in_flight = flight_from && source < *flight_from + flight_samples;
		if (forced)
		{
			const bool clear = !in_flight && (!confirmation_from || source >= *confirmation_from + flight_samples);
			return admit(clear && (stage_pick ? pressing(source, *deadline) : presses(source, *deadline, zero_from)) ? cross : u16{0});
		}
		if (spinning)
			return admit(0);
		// Mask directions so none can arrive after a return to the handicap state.
		if (waiting_state(own))
			return admit(chooser_ ? u16{0} : static_cast<u16>(open & ~directions));
		if ((stage_state || choosing) && in_flight)
			return admit(static_cast<u16>(open & ~directions & ~late));
		return admit(open);
	}

	bool timer::begin(u32 character_seconds, u32 stage_seconds, u32 local_role, bool random_stage, u32 random_stop_draw)
	{
		if (!character_seconds || character_seconds > max_seconds || !stage_seconds || stage_seconds > max_seconds || local_role > 1)
			return false;
		*this = timer{};
		character_frames = character_seconds * boundaries_per_second;
		stage_frames = random_stage ? 0 : stage_seconds * boundaries_per_second;
		role = local_role;
		random_stage_ = random_stage;
		if (random_stage)
		{
			stop_draw = random_stop_draw;
			stop_span = std::min(random_stop_span, stage_seconds * boundaries_per_second);
		}
		armed = true;
		return true;
	}

	bool timer::begin_repick(u32 character_seconds, u32 local_role, u32 chooser)
	{
		if (!character_seconds || character_seconds > max_seconds || local_role > 1 || chooser > 1)
			return false;
		*this = timer{};
		character_frames = character_seconds * boundaries_per_second;
		role = local_role;
		chooser_ = chooser;
		armed = true;
		return true;
	}

	band timer::status(u32 source, const view& now) const
	{
		band out;
		out.random_stage = random_stage_;
		out.chooser = chooser_;
		if (done)
		{
			out.current = phase::finished;
			return out;
		}
		if (!character_from)
			return out;
		const auto left_of = [&](u32 from, u32 frames)
		{
			const u32 spent = source > from ? source - from : 0;
			out.frames = spent >= frames ? 0 : frames - spent;
			out.total = frames;
		};
		if (stage_from)
		{
			out.current = phase::stage;
			out.seconds = remaining(source, *stage_from, stage_frames);
			out.stage_owner = owner;
			left_of(*stage_from, stage_frames);
		}
		else
		{
			out.current = phase::character;
			out.seconds = remaining(source, *character_from, character_frames);
			left_of(*character_from, character_frames);
		}
		for (u32 r = 0; r < 2; ++r)
			out.choosing[r] = now.verified && now.scene == supported_game::scene::character_select &&
			                  (now.state[r] == state_character || now.state[r] == state_handicap);
		return out;
	}

	u16 timer::sample(u32 source, const view& now, u16 word, u32 queued_ahead)
	{
		if (!selecting())
			return word;
		if (now.scene == supported_game::scene::character_select)
			word = static_cast<u16>(word & ~save_load);
		// Stop filtering at battle entry, but ignore the previous game's battle while a continuation is armed.
		if (now.verified && pbd::supported_game::battle_scene(now.scene))
		{
			if (character_from)
				done = true;
			return word;
		}
		// Assignment follows filtering. Include a lead increase on the press itself and one missing entry sample.
		flight_samples = std::max(confirm_flight_samples, queued_ahead + 2);
		const bool fresh = !sampled || source > last_source;
		if (fresh)
		{
			sampled = true;
			last_source = source;
		}
		const u16 physical = word;
		const u16 previous = last_word;
		if (fresh)
		{
			last_word = physical;
			withheld = static_cast<u16>(withheld & physical);
		}
		return filter_sample(source, now, word, previous, fresh);
	}
} // namespace pbd::select_timer
