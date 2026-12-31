#include "Emu/PBD/core/practice/pbd_practice_punish.h"
#include "Emu/PBD/core/practice/pbd_practice_display_model.h"

#include <utility>

namespace pbd::practice::punish
{
	std::string text(const result& value)
	{
		const auto count = [](std::uint32_t frames, const char* one, const char* many)
		{
			return std::to_string(frames) + (frames == 1 ? one : many);
		};
		const std::string gap = frames::signed_frames(value.advantage) + (value.crouching ? " FC" : "");
		const std::string attack = value.startup ? "i" + std::to_string(*value.startup) : std::string("Your attack");
		if (value.outcome == verdict::punished)
			return "PUNISHED\t" + attack + " on " + gap + ", " +
			       (value.frames ? count(value.frames, " frame to spare", " frames to spare") : std::string("with no frame to spare"));
		const auto needed = static_cast<std::uint32_t>(-static_cast<std::int64_t>(value.advantage));
		if (value.startup && *value.startup > needed)
			return "TOO SLOW\t" + attack + " can't punish " + gap + ": use i" + std::to_string(needed) + " or faster";
		return "TOO LATE\t" + attack + " on " + gap + ", " + count(value.frames, " frame late", " frames late");
	}

	void watch::follow_dummy(const frames::calculated& player, const frames::calculated& dummy) noexcept
	{
		if (thrown(dummy))
			close();
		if (!dummy.move || !dummy.contacted || !dummy.impact)
			return;
		const contact_id id{dummy.move, *dummy.impact};
		const bool open_here = m_open && m_open->blocked == id;
		if (m_seen == id && !open_here)
			return;
		// A new contact ends the gap of the one before, also while its own numbers are still unknown.
		if (!open_here)
			m_open.reset();
		const bool block = dummy.outcome == frames::contact::block;
		// Both fighters' free frames may be known only some frames after the block.
		if (block && (!dummy.advantage || !dummy.attacker_ready || !dummy.defender_ready))
			return;
		if (!block || *dummy.advantage >= 0)
		{
			m_open.reset();
			m_seen = id;
			return;
		}
		if (!open_here)
			m_open = window{id, 0, 0, false, thrown(player) ? std::optional<std::uint32_t>(player.move) : std::nullopt};
		m_open->advantage = *dummy.advantage;
		m_open->dummy_ready = *dummy.attacker_ready;
		m_open->crouching = dummy.attacker_state == frames::ready_state::crouch;
	}

	std::optional<result> watch::judge(const frames::calculated& player, const window& gap) noexcept
	{
		const bool hit = player.outcome == frames::contact::hit, blocked = player.outcome == frames::contact::block;
		const bool in_time = *player.impact <= gap.dummy_ready;
		// An attack the game blocked while the readings say the dummy could not guard yet, or a contact of no known
		// kind, gives no verdict rather than a wrong one.
		if ((!hit && !blocked) || (in_time && blocked) || (!in_time && gap.advantage > advice_threshold))
			return std::nullopt;
		result out;
		out.advantage = gap.advantage;
		out.crouching = gap.crouching;
		out.startup = player.startup;
		out.blocked = blocked;
		out.outcome = in_time ? verdict::punished : verdict::late;
		out.frames = static_cast<std::uint32_t>(in_time ? gap.dummy_ready - *player.impact : *player.impact - gap.dummy_ready);
		return out;
	}

	std::optional<result> watch::boundary(const frames::calculated& player, const frames::calculated& dummy, std::int64_t now) noexcept
	{
		follow_dummy(player, dummy);
		if (!m_open)
			return std::nullopt;
		const window gap = *m_open;
		// A counter that went back belongs to a restore; one far past the gap leaves nothing to judge.
		if (now < gap.blocked.impact)
		{
			close();
			return std::nullopt;
		}
		// A throw has no contact frame to judge (the game shows it caught only once the thrower's hold starts), so a throw
		// the player answers with ends the gap without a verdict.
		if (player.move && !player.contacted)
			m_open->attacked = true;
		else if (thrown(player) && (gap.attacked || gap.old_throw != player.move))
		{
			close();
			return std::nullopt;
		}
		if (player.move && player.contacted && player.impact && *player.impact > gap.blocked.impact &&
			*player.impact <= gap.dummy_ready + expiry_frames)
		{
			close();
			return judge(player, gap);
		}
		if (now > gap.dummy_ready + expiry_frames)
			close();
		return std::nullopt;
	}

	bool popup::recovering(tick at, const frames::calculated& dummy) const noexcept
	{
		if (hit || !dummy.last_active || at <= *dummy.last_active || !dummy.ready || at > *dummy.ready || (dummy.alt && at > *dummy.alt) ||
			dummy.state == frames::ready_state::down || dummy.state == frames::ready_state::stun)
			return false;
		return dummy.contacted ? dummy.outcome == frames::contact::block && dummy.impact && *dummy.impact < at : !touched && dummy.whiff;
	}

	label popup::interrupted(tick at, const frames::calculated& dummy) const noexcept
	{
		if (!attack || attack != dummy.move || !dummy.last_active)
			return label::none;
		if (at <= *dummy.last_active)
			return label::counter;
		return recovering(at, dummy) ? label::punish : label::none;
	}

	void popup::holds(popup& own, popup& other, tick now, const frames::calculated& victim) noexcept
	{
		if (own.held && !own.held->acted)
			return;
		// The hold caught its victim on the frame before both halves start. Either half can be committed first.
		const bool noted = own.caught_at && (*own.caught_at == now || *own.caught_at + 1 == now);
		hold next{noted ? own.caught : own.interrupted(now - 1, victim), false, false};
		if (other.held)
			next.word = other.held->word;
		else if (own.held && own.held->opens)
			next.word = label::punish;
		else
		{
			// A throw starts from an attack of the holder's own. A hold that does not is a parry, which only an attack can meet, so
			// it opens a fighter who came into it by itself even when that attack has no readable active frames.
			const bool attempt = other.caught_at && *other.caught_at + 1 == now;
			next.opens = next.word != label::none || (own.acting && !attempt);
		}
		own.drop();
		other.drop();
		own.acting = false;
		own.held = next;
	}

	bool popup::thrown(tick now) noexcept
	{
		if (!held)
			return false;
		if (held->word != label::none)
			show(held->word, now);
		held->word = label::none;
		held->opens = false;
		return true;
	}

	void popup::commit(tick now, std::uint32_t move, const frames::calculated& previous, std::optional<tick> forced) noexcept
	{
		if (attack)
		{
			caught = interrupted(now - 1, previous);
			caught_at = now - 1;
		}
		if (forced)
			free = *forced;
		else
		{
			held.reset();
			acting = true;
		}
		// An extension before control returned cannot turn a partly connected string into a whiff.
		const bool continues = !previous.ready || now <= *previous.ready;
		touched = continues && (touched || previous.contacted);
		hit = continues && (hit || (previous.contacted && previous.outcome != frames::contact::block));
		attack = move;
	}

	void popup::dummy_contact(tick now, frames::contact kind) noexcept
	{
		outgoing = now;
		touched = true;
		if (kind != frames::contact::block)
			hit = true;
	}

	void popup::player_contact(tick now, const frames::calculated& dummy, const recovery& before) noexcept
	{
		// Even a guard, an unread contact or an interruption during startup ends this opportunity. The calculator's
		// last result can otherwise survive through the entire hit reaction and be mistaken for another punish.
		if (attack)
		{
			caught = interrupted(now, dummy);
			caught_at = now;
		}
		const auto move = attack;
		attack = 0;
		acting = false;
		const auto open = std::exchange(held, {});
		// Contact runs before the input scan. A guard chosen on the readiness tick first protects the next tick.
		if (open && open->opens && now <= free)
		{
			pending = candidate{now, false};
			return;
		}
		if (!move || move != before.move || move != dummy.move || !before.last || before.cursor <= before.last ||
			before.cursor > 32767 || before.contact > 1 || (!dummy.contacted && before.contact != 0) || !recovering(now, dummy) ||
			before.cursor - before.last > *dummy.ready - *dummy.last_active)
			return;
		pending = candidate{now, dummy.contacted};
	}

	void popup::boundary(tick now, const frames::calculated& player, const std::optional<result>& judged, const combo_tracker* totals) noexcept
	{
		if (clock && (now < *clock || now - *clock > 1))
			reset();
		const bool floor = player.grounded && player.impact == now;
		landed = player.move && player.contacted && player.impact == now && player.outcome == frames::contact::hit && !floor &&
		         !frames::throw_hold(player.level);
		split = landed && player.starts_combo();
		// The stock panel arrives one update later. Pair it with Attack Info from this contact, even on consecutive hits.
		// A restored moment can already be partway through a corrected combo when the word starts over.
		if (totals && (!clock || split || floor || local_hits))
		{
			local_hits = totals->hits;
			local_damage = totals->damage;
		}
		clock = now;
		if (split && started != now)
		{
			// A new opener owns its own word, even while the old one would still be visible.
			current = label::none;
			combo = false;
		}
		if (!combo && started && now - *started >= shown_frames)
			current = label::none;
		if (pending && pending->impact == now && outgoing != now && landed && !player.blockable &&
			player.level && player.level <= 0xffff &&
			player.label != frames::outcome_label::throw_hit && player.label != frames::outcome_label::juggle &&
			player.label != frames::outcome_label::wall && (!pending->blocked || (judged && judged->outcome == verdict::punished)))
			show(label::punish, now);
		pending.reset();
	}

	label popup::observe(const panel& hud) noexcept
	{
		if (!clock || !hud.valid())
			return label::none;
		// A fresh damaging COUNTER sets 120 then decrements in this very pass.
		return follow(landed && (split || hud.running <= 1), hud.running > 1, hud.combo_visible(), hud.counter == shown_frames - 1);
	}

	label popup::follow(bool opener, bool continuing, bool numbers, bool counter) noexcept
	{
		if (!clock)
			return label::none;
		const tick now = *clock;
		// A restart can clear the running fields before the displayed ones. The old damage must
		// stay gone until the game counts the second hit of the new sequence.
		if (opener)
			stale_combo = true;
		else if (continuing)
			stale_combo = false;
		if (opener && started != now)
		{
			// An actual recovery punish wins over a forced Counter Hit on the same strike.
			if (counter)
				show(label::counter, now);
			else
				current = label::none;
		}
		if (combo && !numbers)
			current = label::none;
		if (visible() && numbers && continuing && !stale_combo)
			combo = true;
		return current;
	}

	indicators popup::completed(tick now, panel hud) noexcept
	{
		if (!clock || now < *clock || now - *clock > 1)
			return last = {};
		if (!hud.valid())
		{
			current = label::none;
			combo = false;
			return last = {};
		}
		if (now == *clock)
			return last;
		// Correct only the local copy while the game still counts hits before the gap. Keep its visibility timer
		// and counter flag, and return to its numbers as soon as it starts a fresh run.
		if (local_hits && hud.running && hud.running <= *local_hits)
			local_hits.reset();
		if (local_hits && hud.hits > *local_hits && hud.combo_visible())
		{
			if (hud.running)
				hud.running = *local_hits;
			hud.hits = *local_hits;
			hud.damage = local_damage;
		}
		observe(hud);
		last = {revealed(now)};
		if (hud.combo_visible() && !stale_combo)
		{
			last.hits = hud.hits;
			last.damage = hud.damage;
		}
		return last;
	}
} // namespace pbd::practice::punish
