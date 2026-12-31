#pragma once

// After the dummy goes negative on block, the next hit can prove a punish through its first free frame.
// The calculator supplies the timings. These readings do not change the game.

#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "Emu/PBD/core/practice/pbd_practice_indicators.h"

#include <cstdint>
#include <optional>
#include <string>

namespace pbd::practice
{
	struct combo_tracker;
}

namespace pbd::practice::punish
{
	// Only offer late advice for gaps of at least ten frames. A timely hit proves itself.
	inline constexpr std::int32_t advice_threshold = -10;
	// A gap the player has not attacked into is over this many frames after the dummy could act again; a hit after that is
	// a new situation, not a late punish.
	inline constexpr std::int64_t expiry_frames = 60;
	// How long the verdict stays on screen, as long as the movement streak pop-up.
	inline constexpr std::uint32_t shown_frames = 120;
	inline constexpr std::uint32_t combo_frames = 180;
	// Count from impact, independently of when its confirmation or the stock panel arrives.
	inline constexpr std::uint32_t word_delay = 11, single_end = 70;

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
		// Only a block that leaves the dummy negative opens a gap. Any other contact ends it.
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

	// The application call identifies the victim. Only ordinary contacts identify a hit or a block.
	constexpr frames::contact applied_kind(std::uint32_t state, std::uint32_t flags) noexcept
	{
		if (state != 0)
			return frames::contact::unavailable;
		switch (flags & 0xf0000000)
		{
		case 0xc0000000: return frames::contact::block;
		case 0x90000000: return frames::contact::hit;
		default: return frames::contact::unavailable;
		}
	}

	// The word follows the first strike that interrupts the dummy's own attack. Capture recovery before the reaction
	// replaces it, then join both sides' contacts and the block verdict at the completed fight boundary.
	class popup
	{
		using tick = frames::tick;
		struct candidate
		{
			tick impact;
			bool blocked;
		};
		std::optional<candidate> pending;
		std::optional<tick> outgoing, clock, started;
		label current = label::none;
		indicators last;
		std::uint32_t attack = 0;
		std::optional<std::uint32_t> local_hits;
		std::uint32_t local_damage = 0;
		bool touched = false, hit = false;
		bool combo = false, landed = false, split = false, stale_combo = false;
		// What the opponent's own attack was doing when it was cut off, and the frame that happened on.
		label caught = label::none;
		std::optional<tick> caught_at;
		// Whether the opponent has moved by itself since it was last hit, blocked or held.
		bool acting = false;
		// The player's throw, parry or reversal. `word` waits for its damage, which an escape never lets through. One that caught
		// an attack and takes no life leaves the opponent open until its first free frame.
		struct hold
		{
			label word;
			bool opens, acted;
		};
		std::optional<hold> held;
		tick free = 0;

		void show(label word, tick now) noexcept
		{
			current = word;
			started = now;
			combo = false;
		}
		void drop() noexcept
		{
			pending.reset();
			held.reset();
			current = label::none;
			attack = 0;
			touched = hit = combo = false;
			stale_combo = true;
		}
		// Whether the opponent's own attack is past its active frames after a whiff or a block, and not free yet.
		bool recovering(tick at, const frames::calculated& dummy) const noexcept;
		label interrupted(tick at, const frames::calculated& dummy) const noexcept;

	public:
		void reset() noexcept
		{
			*this = {};
		}
		// Every dummy commit, with zero for a reaction, throw, non-attack or unverified move. `forced` is the first free frame of a
		// move the dummy was put into; its own motion has none and ends any hold.
		void commit(tick now, std::uint32_t move, const frames::calculated& previous, std::optional<tick> forced = {}) noexcept;
		// The player's own motion. A hold after it is a new one, not the next part of the last.
		void acts() noexcept
		{
			if (held)
				held->acted = true;
		}
		// `own` side entered the holder's half of a throw, parry or reversal and `other` side the held half. A held fighter who
		// turns the hold around takes over the word it would have given.
		static void holds(popup& own, popup& other, tick now, const frames::calculated& victim) noexcept;
		// The held fighter lost life without a strike. Returns whether that belongs to a hold.
		bool thrown(tick now) noexcept;
		// No future punish can rely on a move seen before a gap. An awarded word keeps its clock.
		void interrupt() noexcept
		{
			pending.reset();
			outgoing.reset();
			held.reset();
			caught_at.reset();
			attack = 0;
			touched = hit = acting = false;
		}
		void dummy_contact(tick now, frames::contact kind) noexcept;
		// The move and cursor still running at impact, its inclusive last active cursor, and its contact latch.
		struct recovery
		{
			std::uint32_t move, cursor, last, contact;
		};
		void player_contact(tick now, const frames::calculated& dummy, const recovery& before) noexcept;
		void boundary(tick now, const frames::calculated& player, const std::optional<result>& judged, const combo_tracker* totals = nullptr) noexcept;
		// The game updates these just before drawing Attack Data. Its running count can already be zero while
		// the last combo and damage are still on screen.
		struct panel
		{
			std::uint32_t running, hits, remaining, damage, counter;
			bool valid() const noexcept
			{
				return running <= 99 && hits <= 99 && remaining <= combo_frames && damage <= 999 && counter <= shown_frames;
			}
			bool combo_visible() const noexcept
			{
				return hits > 1 && damage && remaining;
			}
		};
		label observe(const panel& hud) noexcept;
		// A match has the actual contact flag and a local combo tracker in place of the Practice panel.
		label follow(bool opener, bool continuing, bool numbers, bool counter) noexcept;
		// At entry N, the mode update for N-1 has finished. Publish its numbers and word together before
		// boundary(N) consumes the contacts of N. A pause at the same entry retains the last result.
		indicators completed(tick now, panel hud) noexcept;
		label revealed(tick now, bool numbers = true) const noexcept
		{
			if (!started || now - *started < word_delay || (combo ? !numbers : now - *started >= single_end))
				return label::none;
			return current;
		}
		// Internal latch, including the hidden portion. Only revealed() may supply a word to the display.
		bool visible() const noexcept
		{
			return current != label::none;
		}
	};
} // namespace pbd::practice::punish
