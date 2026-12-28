#include "Emu/PBD/core/practice/pbd_practice_punish.h"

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
		if (!dummy.move || !dummy.contacted || !dummy.impact)
			return;
		const contact_id id{dummy.move, *dummy.impact};
		const bool open_here = m_open && m_open->blocked == id;
		if (m_seen == id && !open_here)
			return;
		const bool block = dummy.outcome == frames::contact::block;
		// Both fighters' free frames may be known only some frames after the block.
		if (block && (!dummy.advantage || !dummy.attacker_ready || !dummy.defender_ready))
			return;
		if (!block || *dummy.advantage > punishable)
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
		if ((!hit && !blocked) || (in_time && blocked))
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
} // namespace pbd::practice::punish
