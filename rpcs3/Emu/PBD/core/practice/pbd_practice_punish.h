#pragma once

// Punishment practice: after the player blocks a punishable attack, the next connecting attack says whether it landed
// by the dummy's first free frame. Frames come from the calculator; nothing changes in the game.

#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"

#include <cstdint>
#include <optional>
#include <string>

namespace pbd::practice::punish
{
	// The fastest attacks in the game start on frame 10, so -10 on block is the first gap a player can punish.
	inline constexpr std::int32_t punishable = -10;
	// A gap the player has not attacked into is over this many frames after the dummy could act again; a hit after that is
	// a new situation, not a late punish.
	inline constexpr std::int64_t expiry_frames = 60;
	// How long the verdict stays on screen, as long as the movement streak pop-up.
	inline constexpr std::uint32_t shown_frames = 120;

	enum class verdict : std::uint8_t
	{
		punished,
		late
	};
	struct result
	{
		verdict outcome = verdict::punished;
		// The dummy's attack on block, whether the dummy is free crouching then (the panel's "FC"), and the startup of the
		// player's attack when the frame data has it.
		std::int32_t advantage = 0;
		bool crouching = false;
		std::optional<std::uint32_t> startup;
		// Punished: the frames left before the dummy could block. Late: how many frames after that the attack landed.
		std::uint32_t frames = 0;
		// The late attack was blocked, rather than landing on a dummy that does not guard (for the log; the screen shows it).
		bool blocked = false;
	};

	// The punish pop-up's title and detail.
	std::string text(const result& value);

	// Follows the player and the dummy across boundaries; each blocked attack is judged once.
	class watch
	{
		struct contact_id
		{
			std::uint32_t move = 0;
			std::int64_t impact = 0;
			bool operator==(const contact_id&) const = default;
		};
		struct window
		{
			contact_id blocked;
			std::int32_t advantage = 0;
			std::int64_t dummy_ready = 0;
			// The dummy is free crouching, as the panel's "FC" shows.
			bool crouching = false;
			// The player's result when the gap opened, when that was a throw, and whether an attack of the player's has started
			// since: a throw shown after either is the player's answer to the gap.
			std::optional<std::uint32_t> old_throw;
			bool attacked = false;
		};
		std::optional<window> m_open;
		// The dummy's contact last opened or set aside, so a result that stays on screen is not taken up again.
		std::optional<contact_id> m_seen;

		// A connected throw: the calculator marks it contacted without a contact frame.
		static bool thrown(const frames::calculated& player) noexcept
		{
			return player.move && player.contacted && !player.impact;
		}
		void close() noexcept
		{
			if (m_open)
				m_seen = m_open->blocked;
			m_open.reset();
		}
		// The dummy's latest contact opens a gap on a punishable block; any other contact ends it.
		void follow_dummy(const frames::calculated& player, const frames::calculated& dummy) noexcept;
		// The verdict on the player's attack that connected after the gap opened.
		static std::optional<result> judge(const frames::calculated& player, const window& gap) noexcept;

	public:
		void reset() noexcept
		{
			m_open.reset();
			m_seen.reset();
		}
		bool waiting() const noexcept
		{
			return m_open.has_value();
		}
		// One boundary: both fighters' latest results and the frame counter now. Returns
		// the verdict on the boundary that first shows the player's attack connecting.
		std::optional<result> boundary(const frames::calculated& player, const frames::calculated& dummy, std::int64_t now) noexcept;
	};
} // namespace pbd::practice::punish
