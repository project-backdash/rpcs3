#include "Emu/PBD/core/practice/pbd_practice_stage.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"

namespace pbd::practice::stage
{
	namespace
	{
		// A load that has not reached the fight in this many frames has failed (30 s), and Practice stops waiting for it.
		constexpr std::uint32_t load_limit = 1800;
	} // namespace

	void load_watch::begin(std::uint64_t next_generation, std::uint32_t next_boundary, std::uint32_t next_stage,
		std::array<std::uint32_t, 2> next_rows) noexcept
	{
		*this = {};
		generation = next_generation;
		boundary = next_boundary;
		stage = next_stage;
		rows = next_rows;
		active = true;
	}

	progress load_watch::finish(progress value) noexcept
	{
		active = false;
		return value;
	}

	progress load_watch::step(const snapshot& now) noexcept
	{
		if (!active)
			return progress::none;
		if (now.generation != generation)
		{
			*this = {};
			return progress::none;
		}
		if (now.mode != supported_game::practice_mode)
			return finish(progress::invalid);
		const auto waiting = [&]
		{
			// A fight already running needs only its last few frames.
			return now.boundary - boundary >= load_limit && !advancing ? finish(progress::timed_out) : progress::waiting;
		};
		if (now.scene != supported_game::scene::round_play || now.pending != supported_game::scene::nothing_pending)
		{
			left_arena = true;
			have_counter = false;
			advancing = 0;
			return waiting();
		}
		if (!left_arena)
			return waiting();
		if (now.stage != stage || now.rows != rows)
			return finish(progress::invalid);
		if (now.paused || !now.models_ready)
		{
			have_counter = false;
			advancing = 0;
			return waiting();
		}
		// The first matching frame gives us the counter to check. At expiry the very next frame must advance it.
		const bool first = !have_counter;
		advancing = have_counter && now.counter - previous_counter == 1 ? advancing + 1 : 0;
		previous_counter = now.counter;
		have_counter = true;
		if (first)
			return progress::waiting;
		return advancing >= 3 ? finish(progress::complete) : waiting();
	}
} // namespace pbd::practice::stage
