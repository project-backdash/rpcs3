#include "Emu/PBD/core/practice/pbd_practice_whiff.h"

namespace pbd::practice::frames
{
	void whiff_tracker::clear_whiff(unsigned side)
	{
		attempts[side] = {};
		auto& out = latest[side];
		if (!out.on_whiff)
			return;
		out.on_whiff.reset();
		out.last_active.reset();
		out.ready.reset();
		out.revision = ++revision;
	}

	void whiff_tracker::reset()
	{
		attempts = {};
		current = {};
		latest = {};
		clock.reset();
		for (auto& out : latest)
			out.revision = ++revision;
	}

	void whiff_tracker::boundary(tick frame)
	{
		if (clock && frame != *clock && frame != *clock + 1)
			reset();
		clock = frame;
	}

	void whiff_tracker::commit(unsigned side, std::uint32_t move, std::optional<std::uint32_t> attack_startup, bool attack,
		std::optional<std::uint32_t> fixed_last_active)
	{
		if (side > 1 || !clock)
			return;
		current[side] = move;
		attempts[side] = {};
		if (!attack_startup && !attack)
			return;
		latest[side] = {move, ++revision, attack_startup};
		if (attack_startup && fixed_last_active && *fixed_last_active >= *attack_startup && *fixed_last_active <= 32767)
			attempts[side] = {true, *clock, *fixed_last_active};
	}

	void whiff_tracker::applied_contact(unsigned attacker)
	{
		if (attacker <= 1 && clock)
			clear_whiff(attacker);
	}

	void whiff_tracker::actionable(unsigned side, std::uint32_t move, std::uint32_t cursor)
	{
		if (side > 1 || !clock)
			return;
		auto& attempt = attempts[side];
		const tick elapsed = *clock - attempt.started;
		if (!attempt.active || current[side] != move || cursor < attempt.last_active || elapsed != cursor - 1 || elapsed >= 600)
			return;
		auto& out = latest[side];
		// A standing fighter takes its next action on the update after this one. Count from the last active frame to that
		// first free frame; where the idle animation ends does not matter.
		out.last_active = attempt.started + attempt.last_active - 1;
		out.ready = *clock + 1;
		out.on_whiff = -static_cast<std::int32_t>(*out.ready - *out.last_active);
		out.revision = ++revision;
		attempt.active = false;
	}

	void whiff_tracker::reject_recovery(unsigned side, std::uint32_t move)
	{
		if (side <= 1 && current[side] == move)
			clear_whiff(side);
	}
} // namespace pbd::practice::frames
