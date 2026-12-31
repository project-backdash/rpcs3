#pragma once

#include "Emu/PBD/core/display/pbd_match_indicator_view.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/practice/pbd_practice_display_model.h"
#include "Emu/PBD/core/practice/pbd_practice_punish.h"

#include <array>
#include <cstdint>
#include <optional>
#include <variant>

namespace pbd::match_indicators
{
	namespace frames = practice::frames;
	namespace punishment = practice::punish;
	using frames::tick;
	using u32 = std::uint32_t;

	struct sample
	{
		tick now = 0;
		std::array<u32, 2> life{};
		u32 scene = 0, phase = 0;
		std::array<bool, 2> guards{};
		bool fighting() const noexcept
		{
			return scene == supported_game::scene::round_play && phase == supported_game::battle_phase::fight;
		}
	};
	struct move
	{
		u32 address = 0, cursor = 0, direction = 0;
		bool holding = false;
		u32 flags = 0, state = 0;
		bool own = false, neutral = false;
		u32 first = 0, last = 0, length = 0;
		std::optional<frames::readiness_reading> readiness{};
	};
	struct strike
	{
		frames::contact kind = frames::contact::unavailable;
		frames::outcome_label label = frames::outcome_label::none;
		u32 level = 0, attack = 0;
		bool blockable = false, counter = false, grounded = false;
		punishment::popup::recovery before{};
		std::optional<frames::readiness_reading> recovery{};
	};

	// Deliver each callback in execution order. A trade can have several events before the next life sample.
	struct combat_event
	{
		unsigned side = 0; // The committing fighter or the attacker.
		tick now = 0;
		std::variant<std::monostate, move, strike> action;
	};

	// All arrays of results are indexed by attacker. A fighter's own commit arms the other fighter's opportunity.
	class judge
	{
		struct fighter
		{
			punishment::watch watch;
			punishment::popup word;
			practice::combo_tracker combo;
			std::optional<tick> last_hit;
			bool hit = false, split = false, marked = false, floor = false;
			std::optional<bool> resting;
		};
		frames::calculator data;
		std::array<fighter, 2> fighters{};
		std::optional<sample> previous;

	public:
		bool active() const noexcept
		{
			return previous.has_value();
		}
		const frames::calculator& calculated() const noexcept
		{
			return data;
		}
		bool continues(tick now) const noexcept
		{
			return previous && (previous->now == now || previous->now + 1 == now);
		}
		// A missed callback breaks the evidence for a follow-up, not the completed result. Only a
		// continuous fight boundary can carry its original damage and expiry forward.
		void missed() noexcept
		{
			data.reset();
			for (auto& out : fighters)
			{
				out.watch.reset();
				out.word.interrupt();
				out.combo.active = false;
				out.resting.reset();
				out.hit = out.split = out.marked = out.floor = false;
			}
		}
		void apply(const combat_event& event) noexcept
		{
			if (event.side >= fighters.size())
				return;
			if (const auto* m = std::get_if<move>(&event.action))
				commit(event.side, event.now, *m);
			else if (const auto* hit = std::get_if<strike>(&event.action))
				contact(event.side, event.now, *hit);
		}

	private:
		void commit(unsigned side, tick now, const move& m) noexcept
		{
			data.boundary(now);
			const bool reaction = data.reacting(side, now);
			const bool attacks = frames::attack_window(m.first, m.last, m.length) || m.holding;
			const auto startup = frames::startup(m.first, m.last, m.length, attacks);
			const bool own = frames::own_motion(reaction, m.cursor, m.direction, m.holding, m.own, m.state, m.flags);
			auto& other = fighters[1 - side];
			const auto forced = !own && m.readiness ? std::optional<tick>(now - m.cursor + m.readiness->free) : std::nullopt;
			other.word.commit(now, own && startup ? m.address : 0, data.latest[side], forced);
			if (own)
				fighters[side].word.acts();
			fighters[side].resting = m.neutral && !reaction;
			data.commit_reading(side, m.address, now, m.cursor, m.readiness, attacks,
				attacks && m.last ? std::optional{m.last} : std::nullopt, m.direction == 1 ? startup : std::nullopt,
				(m.flags & frames::wall_flag) != 0, false, own);
			if (m.holding)
			{
				data.throw_connected(side);
				punishment::popup::holds(fighters[side].word, other.word, now, data.latest[1 - side]);
				for (auto& fighter : fighters)
				{
					fighter.combo.reset();
					fighter.last_hit.reset();
					fighter.hit = fighter.marked = fighter.split = fighter.floor = false;
				}
			}
		}

		void contact(unsigned attacker, tick now, const strike& hit) noexcept
		{
			data.boundary(now);
			auto& own = fighters[attacker];
			auto& other = fighters[1 - attacker];
			other.word.dummy_contact(now, hit.kind == frames::contact::block && !hit.recovery ? frames::contact::unavailable : hit.kind);
			const auto& current = data.latest;
			const bool strike_hit = hit.kind == frames::contact::hit && hit.label != frames::outcome_label::throw_hit && !frames::throw_hold(hit.level);
			const bool known = strike_hit && !hit.blockable && current[attacker].move == hit.attack;
			if (!frames::throw_hold(hit.level))
				own.word.player_contact(now, current[1 - attacker], known ? hit.before : punishment::popup::recovery{});
			data.applied_contact(attacker, hit.kind, now, hit.label, hit.level, hit.blockable, hit.grounded);
			// The victim's airborne state can hide the ordinary hit kind. The move still identifies a juggle,
			// and finish requires a life drop before counting it. This cannot establish a punish.
			const bool juggle = hit.kind == frames::contact::unavailable && hit.label == frames::outcome_label::juggle && !frames::throw_hold(hit.level);
			if (hit.grounded)
			{
				own.floor = true;
				other.resting = false;
			}
			else if (strike_hit || juggle)
			{
				own.hit = true;
				own.split |= current[attacker].starts_combo();
				own.marked = hit.counter;
				other.resting = false;
			}
			else
				own.combo.active = false;
			data.reread(attacker, hit.attack, hit.recovery);
		}

	public:
		// The boundary after combat supplies both life values together. A repeated presentation is no battle update.
		void finish(const sample& end) noexcept
		{
			if (previous && previous->now == end.now)
				return;
			if (!previous || previous->now + 1 != end.now)
			{
				*this = {};
				previous = end;
				return;
			}
			data.boundary(end.now, end.guards);
			for (unsigned side = 0; side < 2; ++side)
			{
				auto& out = fighters[side];
				const auto& player = data.latest[side];
				const auto& dummy = data.latest[1 - side];
				const auto verdict = out.watch.boundary(player, dummy, end.now);
				const u32 damage = practice::damage_dealt(previous->life[1 - side], end.life[1 - side]);
				const bool wall = damage && !out.hit && data.wall_damage(1 - side);
				if (wall)
					out.combo.wall(damage);
				else if (damage && !out.hit && !out.floor)
				{
					out.combo.reset();
					if (!out.word.thrown(end.now))
						out.word.reset();
				}
				if (out.floor || (out.hit && !damage))
					out.word.boundary(end.now, {}, {});
				else
					out.word.boundary(end.now, player, verdict);
				// Retire the run with its display, before a hit on the expiry frame can refresh it.
				if (out.last_hit && end.now - *out.last_hit >= punishment::combo_frames)
				{
					out.combo.active = false;
					out.last_hit.reset();
				}
				if (out.floor && damage)
					out.combo.ground();
				else
					out.combo.frame(out.hit ? damage : 0, fighters[1 - side].resting, out.split);
				if (damage && out.hit)
					out.last_hit = end.now;
				const bool opener = damage && out.hit && out.combo.hits == 1;
				out.word.follow(opener, out.combo.active && out.combo.hits > 1, out.combo.hits > 1 && out.last_hit, out.marked);
				out.hit = out.split = out.marked = out.floor = false;
			}
			previous = end;
		}
		// The game binds the left life bar to the first actor and the right one to the second once, at start-up, so a fighter's
		// block stays at its own index whichever side of the screen it stands on.
		picture view(tick now) const noexcept
		{
			if (!previous || now < previous->now)
				return {};
			picture result{};
			for (unsigned side = 0; side < 2; ++side)
			{
				const auto& from = fighters[side];
				auto& shown = result[side];
				if (from.combo.hits >= 2 && from.last_hit && now - *from.last_hit < punishment::combo_frames)
				{
					shown.hits = from.combo.hits;
					shown.damage = from.combo.damage;
				}
				const auto event = from.word.revealed(now, shown.hits != 0);
				shown.punish = event == punishment::label::punish;
				shown.counter = event == punishment::label::counter;
			}
			return result;
		}
	};

	// A slot tagged N holds the position BEFORE input N, including all combat through N-1. Only the executing
	// copy ever sees events. A correction starts from the exact earlier copy and replaces each later slot in turn.
	class feed
	{
		struct slot
		{
			u32 index = 0, visible_from = 0;
			judge saved;
		};
		std::array<slot, 64> history{};
		judge running;
		u32 first = 0, head = 0;
		bool started = false;

	public:
		void clear() noexcept
		{
			started = false;
			running = {};
		}
		judge* events() noexcept
		{
			return running.active() ? &running : nullptr;
		}
		void restore(u32 index) noexcept
		{
			const auto& row = history[index % history.size()];
			if (!started || index < first || index > head || row.index != index)
			{
				clear();
				return;
			}
			head = index;
			running = row.saved;
		}
		picture boundary(u32 index, u32 published, const std::optional<sample>& reading) noexcept
		{
			if (!started || index != head + 1)
			{
				first = index;
				started = true;
				running = {};
			}
			// Keep earlier slots for correction, but never bring an old round or a missed reading
			// back on screen while the confirmed prefix is still catching up.
			const bool valid = reading && reading->fighting();
			auto& row = history[index % history.size()];
			row.visible_from = valid && running.continues(reading->now) ? history[head % history.size()].visible_from : index;
			if (valid)
				running.finish(*reading);
			else
				running = {};
			head = index;
			row.index = index;
			row.saved = running;
			const u32 through = (std::min)(published, head);
			const auto& final = history[through % history.size()];
			// Only the game clock comes from the present. Late confirmation does not start another eleven-frame delay.
			return valid && through >= row.visible_from && final.index == through ? final.saved.view(reading->now) : picture{};
		}
	};
} // namespace pbd::match_indicators
