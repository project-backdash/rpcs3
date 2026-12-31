#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"

#include <algorithm>

namespace pbd::practice::frames
{
	namespace
	{
		std::optional<std::int32_t> whiff_recovery(const calculated& out)
		{
			if (!out.ready || !out.last_active)
				return {};
			return static_cast<std::int32_t>(*out.last_active - (*out.ready + 1));
		}

		std::optional<std::int64_t> absolute(std::int64_t origin, std::optional<std::uint32_t> offset)
		{
			return offset ? std::optional<std::int64_t>(origin + *offset) : std::nullopt;
		}

		// The states in which the fighter decides between the plain branch and an escape.
		bool chooses(ready_state state)
		{
			return state == ready_state::down || state == ready_state::stun;
		}

		// Primary advantage with neither fighter doing anything, and the alternative of the fighter with the choice, both as
		// the defender's free frame minus the attacker's.
		void evaluate(calculated& out)
		{
			out.advantage.reset();
			out.alternative.reset();
			out.guard_advantage.reset();
			if (out.attacker_ready && out.defender_ready)
				out.advantage = static_cast<std::int32_t>(*out.defender_ready - *out.attacker_ready);
			out.defender_chooses = out.defender_ready && chooses(out.defender_state);
			if (out.advantage && out.defender_guard && !out.defender_chooses && *out.defender_guard < *out.defender_ready)
				out.guard_advantage = static_cast<std::int32_t>(*out.defender_guard - *out.attacker_ready);
			if (out.defender_chooses)
			{
				if (out.defender_alt && out.attacker_ready)
					out.alternative = static_cast<std::int32_t>(*out.defender_alt - *out.attacker_ready);
			}
			else if (chooses(out.attacker_state) && out.attacker_alt && out.defender_ready)
				out.alternative = static_cast<std::int32_t>(*out.defender_ready - *out.attacker_alt);
		}

		std::optional<std::int32_t> whiff_through_alternative(const calculated& out)
		{
			if (!out.alt || !out.last_active || !chooses(out.state))
				return {};
			return static_cast<std::int32_t>(*out.last_active - (*out.alt + 1));
		}
	} // namespace

	void calculator::remember(unsigned side, std::int64_t origin, const std::optional<readiness_reading>& reading)
	{
		auto& mine = readings[side];
		mine = {};
		if (!reading)
			return;
		mine.valid = true;
		mine.data = *reading;
		mine.ready = origin + reading->free;
		mine.state = reading->state;
		// Only a fighter that is down or stunned has a choice. Elsewhere an escape's input (a sidestep or sway out of a
		// recovery) is a cancel like any other.
		if (!chooses(reading->state) || !reading->escape)
			return;
		mine.alt = absolute(origin, reading->escape);
		std::uint32_t last = 0;
		for (std::uint32_t index = 0; index < reading->route_count && index < reading->routes.size(); ++index)
			last = (std::max)(last, reading->routes[index].close);
		mine.close = origin + last;
	}

	void calculator::settle(unsigned side, branch taken, std::optional<std::int64_t> realized)
	{
		auto& mine = readings[side];
		mine.settled = true;
		if (taken == branch::alternative)
			mine.alt = realized;
		if (defends[side])
		{
			auto& out = latest[1 - side];
			if (taken == branch::alternative)
				out.defender_alt = realized;
			evaluate(out);
			if (out.defender_chooses)
				out.taken = taken;
			out.revision = ++revision;
		}
		if (drives[side])
		{
			auto& out = latest[side];
			if (taken == branch::alternative)
			{
				out.alt = realized;
				if (out.attacker_ready)
					out.attacker_alt = realized;
			}
			evaluate(out);
			out.whiff_alternative = out.whiff ? whiff_through_alternative(out) : std::nullopt;
			if (!out.defender_chooses && chooses(out.defender_ready ? out.attacker_state : out.state))
				out.taken = taken;
			out.revision = ++revision;
		}
	}

	void calculator::observed_free(unsigned side, std::int64_t frame)
	{
		startups[side].reset();
		readings[side].ready = frame;
		if (drives[side])
		{
			auto& out = latest[side];
			out.ready = frame;
			if (out.defender_ready)
				out.attacker_ready = frame;
			evaluate(out);
			if (out.whiff)
				out.whiff = whiff_recovery(out);
			out.revision = ++revision;
		}
		if (defends[side])
		{
			auto& out = latest[1 - side];
			out.defender_ready = frame;
			evaluate(out);
			out.revision = ++revision;
		}
	}

	bool calculator::choose_reading(const move_commit& c, bool attack, bool after_attack)
	{
		// The choice of the side's latest reading: one of its escapes committed in time (its free frame counts from this
		// commit), or the plain branch once that time is over.
		bool chose = false;
		if (const auto& mine = readings[c.side]; mine.valid && !mine.settled && mine.alt)
		{
			if (c.at <= mine.close)
				for (std::uint32_t index = 0; index < mine.data.route_count && index < mine.data.routes.size(); ++index)
					if (mine.data.routes[index].target == c.move)
					{
						settle(c.side, branch::alternative, c.origin + mine.data.routes[index].rest);
						chose = true;
						break;
					}
			if (!chose && c.at > mine.close)
				settle(c.side, branch::primary);
		}
		// An attack out of a stance before the frame the move data gave: the stance let the fighter act on the frame before.
		if (const auto& mine = readings[c.side];
			attack && !after_attack && mine.valid && mine.state == ready_state::stance && mine.ready && c.at <= *mine.ready)
			observed_free(c.side, c.at - 1);
		return chose;
	}

	void calculator::update_recovery(calculated& own, const move_commit& c)
	{
		own.ready = c.ready;
		own.alt = c.alt;
		own.state = c.state;
		if (own.defender_ready)
		{
			own.attacker_ready = c.ready;
			own.attacker_alt = c.alt;
			own.attacker_state = c.state;
			evaluate(own);
			if (!own.defender_chooses)
				own.taken = branch::none;
		}
	}

	bool calculator::apply_reaction(const move_commit& c, bool reaction)
	{
		bool reacted = false;
		if (auto& wait = pending[1 - c.side]; wait.active)
		{
			wait.active = false;
			auto& out = latest[1 - c.side];
			if (reaction)
			{
				reacted = true;
				if (wait.hit && c.reading)
				{
					// A crumple escape reaches a guarding move after the command executes. A floor escape is a tech roll.
					auto& first = guard_from[c.side];
					first = absolute(c.origin, c.reading->guard);
					if (c.state == ready_state::stun && c.alt && (!first || *c.alt < *first))
						first = c.alt;
				}
				remember(c.side, c.origin, c.reading);
				defends[c.side] = !wait.replaced;
				drives[c.side] = false;
				// In a trade each attacker's recovery is the reaction to the other hit. Either reaction can arrive first.
				if (auto& own = latest[c.side]; own.contacted && own.impact == wait.at)
				{
					update_recovery(own, c);
					own.revision = ++revision;
				}
				if (wait.replaced)
					return true;
				out.reaction = c.move;
				out.attacker_ready = out.ready;
				out.attacker_alt = out.alt;
				out.attacker_state = out.state;
				out.defender_ready = c.ready;
				out.defender_alt = c.alt;
				out.defender_state = c.state;
				// The reaction's flags alone read as a fall. Its loaded path has the crumple's break.
				if (c.state == ready_state::stun && (out.label == outcome_label::launch || out.label == outcome_label::knockdown))
					out.label = outcome_label::none;
				out.defender_guard = c.reading && c.reading->guard ? std::optional(c.origin + *c.reading->guard - 1) : std::nullopt;
				out.taken = branch::none;
				evaluate(out);
				out.revision = ++revision;
			}
		}
		return reacted;
	}

	void calculator::apply_wall(unsigned side)
	{
		auto& out = latest[1 - side];
		if (out.move && out.contacted && (out.label != outcome_label::wall || out.advantage))
		{
			out.label = outcome_label::wall;
			out.advantage.reset();
			out.guard_advantage.reset();
			out.defender_ready.reset();
			out.defender_guard.reset();
			out.revision = ++revision;
		}
	}

	void calculator::start_attack(const move_commit& c, std::optional<std::uint32_t> last_active, std::optional<std::uint32_t> startup)
	{
		auto& own = latest[c.side];
		// A string's next hit can start on the frame the last one's reaction does, before it.
		pending[c.side].replaced = true;
		struck[c.side] = false;
		own = {c.move, 0, ++revision};
		own.startup = startup;
		own.ready = c.ready;
		own.alt = c.alt;
		own.state = c.state;
		if (last_active && *last_active >= c.cursor)
			own.last_active = c.origin + *last_active;
		remember(c.side, c.origin, c.reading);
		drives[c.side] = true;
		// The new result no longer follows the opponent's reading, whose choice belonged to the result replaced.
		defends[c.side] = defends[1 - c.side] = false;
	}

	bool calculator::follows_path(const move_commit& c) const
	{
		// The plain path's own next moves (a landing, a stance's loop) follow by themselves and are not cancels.
		if (const auto& mine = readings[c.side]; mine.valid)
			for (std::uint32_t index = 0; index < mine.data.path_count && index < mine.data.path.size(); ++index)
				if (mine.data.path[index] == c.move)
					return true;
		return false;
	}

	void calculator::continue_move(const move_commit& c, bool reacted, bool chose)
	{
		auto& own = latest[c.side];
		// Once it was hit or thrown, its moves are no longer cancels of its own attack.
		if (reacted || chose || struck[c.side] || follows_path(c))
			return;
		// A move entered before the attack that lets the attacker act again changes the shown advantage; moves from
		// the first free frame on do not.
		if (!own.move || !own.ready || c.at >= *own.ready)
			return;
		update_recovery(own, c);
		remember(c.side, c.origin, c.reading);
		drives[c.side] = true;
		defends[c.side] = false;
		if (own.whiff)
		{
			own.whiff = whiff_recovery(own);
			own.whiff_alternative = whiff_through_alternative(own);
			own.taken = branch::none;
		}
		own.revision = ++revision;
	}

	void calculator::reset()
	{
		motions = {};
		startups = {};
		pending = {};
		guard_from = {};
		struck = {};
		walled = {};
		latest = {};
		previews = {};
		shown = {};
		for (auto& out : latest)
			out.revision = ++revision;
		readings = {};
		drives = {};
		defends = {};
		attacking = {};
	}

	void calculator::clear_preview(unsigned side)
	{
		if (side > 1 || !previews[side])
			return;
		previews[side].reset();
		latest[side].revision = ++revision;
	}

	void calculator::preview_cancel(unsigned side, std::uint32_t source, std::uint32_t target, tick now, tick commits,
		std::uint32_t cursor, const std::optional<readiness_reading>& data)
	{
		if (side > 1)
			return;
		const auto& own = latest[side];
		if (!data || !target || target == source || !cursor || !motions[side].known || motions[side].move != source ||
			!drives[side] || struck[side] || !own.move || !own.ready || commits < now || static_cast<std::int64_t>(commits) >= *own.ready)
		{
			clear_preview(side);
			return;
		}
		const auto& prior = previews[side];
		if (prior && prior->source == source && prior->target == target && prior->commits == commits && prior->cursor == cursor && prior->data == *data)
			return;
		previews[side] = queued_cancel{source, target, cursor, ++revision, commits, *data};
	}

	void calculator::check_queue(unsigned side, std::uint32_t source, std::uint32_t target)
	{
		if (side < 2 && previews[side] && (previews[side]->source != source || previews[side]->target != target))
			clear_preview(side);
	}

	const std::array<calculated, 2>& calculator::displayed()
	{
		shown = latest;
		for (unsigned side = 0; side < 2; ++side)
			if (const auto& queued = previews[side])
			{
				auto projected = *this;
				projected.previews = {};
				projected.commit_reading(side, queued->target, queued->commits, queued->cursor, queued->data, false);
				shown[side] = projected.latest[side];
				shown[side].revision = (std::max)(latest[side].revision, queued->revision);
			}
		return shown;
	}

	bool calculator::reacting(unsigned side, tick now) const
	{
		if (side > 1)
			return false;
		const auto& wait = pending[1 - side];
		return wait.active && now >= wait.at && now - wait.at <= reaction_delay;
	}

	void calculator::commit_reading(unsigned side, std::uint32_t move, tick now, std::uint32_t cursor, const std::optional<readiness_reading>& data,
		bool attack, std::optional<std::uint32_t> last_active, std::optional<std::uint32_t> startup, bool wall,
		bool windup, bool own)
	{
		if (side > 1)
			return;
		clear_preview(side);
		const std::int64_t at = now, origin = at - cursor;
		const bool reaction = reacting(side, now);
		const auto& prior = latest[side];
		// A non-attack the fighter entered by itself (a cancel into a sway, a sidestep or a stance) frees it where its own
		// inputs open; a reaction's inputs do not.
		std::optional<readiness_reading> reading = data;
		if (reading && !reaction && reading->own)
		{
			reading->free = *reading->own;
			reading->state = ready_state::stance;
		}
		motions[side] = {true, move, origin};
		const std::optional<std::int64_t> ready = reading ? std::optional<std::int64_t>(origin + reading->free) : std::nullopt;
		const auto alt = reading ? absolute(origin, reading->escape) : std::nullopt;
		const auto state = reading ? reading->state : ready_state::stand;
		const bool after_attack = attacking[side];
		attacking[side] = attack;
		const move_commit c{side, move, cursor, at, origin, reading, ready, alt, state};
		const bool chose = choose_reading(c, attack, after_attack);
		// A new input can take the fighter straight from recovery to movement. An automatic continuation
		// or a roll taken during a fall does not establish a chance to guard.
		if (own && struck[side] && !reaction && !wall && !chose && !follows_path(c))
		{
			const auto& mine = readings[side];
			if ((!mine.ready || at >= *mine.ready || attack) && (!guard_from[side] || at < *guard_from[side]))
				guard_from[side] = at;
		}
		// An attack out of a stance can prove the preceding move was already free. Use that observed frame before
		// deciding whether the attack continues its startup sequence.
		if (reaction)
			startups[side].reset();
		const auto measured = startups[side].commit(now, cursor, attack, windup && !reaction,
			!reaction && !struck[side] && prior.move && prior.ready && at < *prior.ready, startup, last_active);
		if (startups[side].skipped())
			latest[side].startup.reset();
		const bool reacted = apply_reaction(c, reaction);
		if (wall && struck[side])
		{
			// The wall replaces the reaction before this tick's contact check. Only a past opening still counts.
			if (guard_from[side] && at <= *guard_from[side])
				guard_from[side].reset();
			walled[side] = true;
			apply_wall(side);
		}
		if (attack)
		{
			start_attack(c, last_active, measured);
			return;
		}
		continue_move(c, reacted, chose);
	}

	void calculator::throw_connected(unsigned side)
	{
		if (side > 1)
			return;
		guard_from = {};
		if (!latest[side].move)
			return;
		auto& own = latest[side];
		if (!own.startup)
			own.startup = startups[side].connected();
		own.contacted = true;
		own.label = outcome_label::throw_hit;
		own.level = throw_level;
		own.whiff.reset();
		struck[1 - side] = true;
		walled[1 - side] = false;
		own.revision = ++revision;
	}

	void calculator::boundary(tick now, std::array<bool, 2> guards)
	{
		for (unsigned side = 0; side < 2; ++side)
		{
			// The impact row can still show the old stance until the queued reaction takes over.
			auto& first = guard_from[side];
			if (guards[side] && struck[side] && latest[1 - side].impact != now && !reacting(side, now) && (!first || now < *first))
				first = now;
			if (previews[side] && now > previews[side]->commits && now - previews[side]->commits > 1)
				clear_preview(side);
		}
		for (auto& out : latest)
		{
			if (!out.move || out.contacted || out.whiff || !out.last_active || static_cast<std::int64_t>(now) <= *out.last_active)
				continue;
			out.whiff = whiff_recovery(out);
			out.whiff_alternative = whiff_through_alternative(out);
			if (out.whiff)
				out.revision = ++revision;
		}
		for (unsigned side = 0; side < 2; ++side)
			if (const auto& mine = readings[side]; mine.valid && !mine.settled && mine.alt && static_cast<std::int64_t>(now) > mine.close)
				settle(side, branch::primary);
	}

	void calculator::applied_contact(unsigned attacker, contact kind, tick now, outcome_label label, std::uint32_t level,
		bool blockable, bool grounded)
	{
		if (attacker > 1)
			return;
		clear_preview(1 - attacker);
		auto& out = latest[attacker];
		const auto& own = motions[attacker];
		out.contacted = true;
		out.outcome = kind;
		out.impact = now;
		out.label = label;
		out.level = level;
		out.blockable = blockable;
		out.grounded = grounded;
		auto& first = guard_from[1 - attacker];
		out.escapable = kind == contact::hit && first && now >= *first;
		first.reset();
		struck[1 - attacker] = true;
		walled[1 - attacker] = false;
		startups[1 - attacker].reset();
		out.reaction = 0;
		out.advantage.reset();
		out.attacker_ready.reset();
		out.defender_ready.reset();
		out.whiff.reset();
		out.revision = ++revision;
		pending[attacker] = {};
		out.attacker_alt.reset();
		out.defender_alt.reset();
		out.defender_guard.reset();
		out.alternative.reset();
		out.guard_advantage.reset();
		out.whiff_alternative.reset();
		out.attacker_state = out.defender_state = ready_state::stand;
		out.defender_chooses = false;
		out.taken = branch::none;
		// The fighter it hit was interrupted: its own attack neither whiffed nor follows the reaction as a cancel.
		auto& interrupted = latest[1 - attacker];
		if (interrupted.move && !interrupted.contacted && !interrupted.whiff)
		{
			interrupted.ready.reset();
			interrupted.last_active.reset();
			interrupted.alt.reset();
		}
		drives[1 - attacker] = false;
		// The attacker must still be in the attack the panel shows; a contact from anything else has no number.
		if (kind == contact::unavailable || !own.known || own.move != out.move)
			return;
		pending[attacker] = {true, now, kind == contact::hit};
	}

	void calculator::reread(unsigned attacker, std::uint32_t move, const std::optional<readiness_reading>& reading)
	{
		if (attacker > 1 || !reading)
			return;
		auto& own = latest[attacker];
		if (!motions[attacker].known || motions[attacker].move != move || own.move != move)
			return;
		const std::int64_t origin = motions[attacker].origin;
		own.ready = origin + reading->free;
		own.alt = absolute(origin, reading->escape);
		own.state = reading->state;
		remember(attacker, origin, reading);
		drives[attacker] = true;
		own.revision = ++revision;
	}
} // namespace pbd::practice::frames
