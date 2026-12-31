#pragma once

// When a gated screen may end: a load before the battle, or a round's result screen while a copying fighter's next style
// loads. Both PCs decide from the first index at which each was ready. See docs/design/netcode-session-digests.md.

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/peer/pbd_peer_announcements.h"
#include "Emu/PBD/core/session/pbd_mismatch_transition.h"

#include <array>
#include <cstdint>

namespace pbd::exit_gate_rule
{
	using u32 = std::uint32_t;

	// Whether a ready index + 1 (0: none) lets a screen end at `boundary`.
	constexpr bool due(u32 ready, u32 boundary, u32 lag) noexcept
	{
		// Widened: the other PC's index near the top of its range must not wrap into an early end on this PC alone.
		return ready && std::uint64_t{ready} - 1 + lag <= boundary;
	}
	// Whether this PC knows enough about the other one to decide `boundary`: its ready index, or that it was not ready
	// `lag` earlier.
	constexpr bool decided(u32 remote_ready, u32 remote_through, u32 boundary, u32 lag) noexcept
	{
		return remote_ready || std::uint64_t{remote_through} + lag > boundary;
	}

	using ready_ring = pbd::peer_announcements::peer_ring<pbd::peer_announcements::announced_word>;

	// A press the other PC predicted wrongly moves its first sight of a screen by the few boundaries a rollback spans, and a
	// round takes far longer than this. So sights this close are one screen, on both PCs.
	inline constexpr u32 one_screen = 60;

	// A battle segment holds one result screen per round, so the ready index of a later screen replaces an earlier one. Within
	// one screen the first index stays.
	inline void keep_ready(ready_ring& ring, u32 segment, u32 ready) noexcept
	{
		auto& slot = ring.slot(segment);
		if (slot.number != segment || ready > std::uint64_t{slot.value} + one_screen)
			slot = {segment, ready};
	}
	// The ready index + 1 the other PC announced for the screen `from` belongs to (0: a load). One from an earlier round is
	// at most `from`.
	inline u32 ready_for(const ready_ring& ring, u32 segment, u32 from) noexcept
	{
		return ring.known(segment) && ring.slot(segment).value > from ? ring.slot(segment).value : 0u;
	}

	enum class screen
	{
		other,   // no result screen that waits for a style
		loading, // waits, and the style is not loaded on this PC
		loaded,
	};

	// What the game is about to run, read as its own test reads it. `read(address, data, size)` copies guest memory.
	template <typename Read>
	screen look(Read&& read)
	{
		pbd::mismatch_bundle::word phase{};
		if (!read(game_address::pending_phase, phase.data(), 4) ||
			pbd::bytes::be32(phase.data()) != supported_game::battle_phase::last_result)
			return screen::other;
		// As the exit test does it: the first copying fighter's side only, both of its styles' resources.
		for (u32 actor = 0; actor < 2; ++actor)
		{
			std::array<std::uint8_t, 2> fighter{}, side{};
			if (!read(game_address::actor(actor) + actor_field::fighter, fighter.data(), 2) || fighter[0] ||
				fighter[1] != game_address::mokujin)
				continue;
			if (!read(game_address::actor(actor) + actor_field::side, side.data(), 2) || side[0] || side[1] > 1)
				return screen::loading;
			for (u32 method = 0; method < 2; ++method)
				if (pbd::mismatch_bundle::resource entry; !entry.sample(read, side[1], method))
					return screen::loading;
			return screen::loaded;
		}
		return screen::other;
	}

	// The result screen a battle segment currently holds. Only a PC whose peer holds them too holds one.
	class round_exit
	{
		u32 peer_segment = 0, first = 0, last = 0, open_at = 0;
		bool shown = false;

		bool same(u32 boundary) const noexcept
		{
			return shown && boundary <= last + one_screen;
		}

	public:
		// The other PC holds the result screens of battle segment `segment`.
		void peer_holds(u32 segment) noexcept
		{
			if (segment > peer_segment)
				peer_segment = segment;
		}
		// A new segment starts; what the other PC announced stays.
		void restart() noexcept
		{
			first = last = open_at = 0;
			shown = false;
		}
		// At a fresh boundary of battle segment `segment`: whether this is a held screen. A new one starts with nothing
		// ready or open, and `ready` takes the first boundary at which this PC's style is loaded, plus 1.
		bool watch(u32 boundary, u32 segment, screen seen, u32& ready, bool& opened, bool& waiting) noexcept
		{
			if (seen == screen::other || peer_segment < segment)
				return false;
			if (!same(boundary))
			{
				shown = true;
				first = boundary;
				open_at = 0;
				ready = 0;
				opened = waiting = false;
			}
			last = boundary;
			if (!ready && seen == screen::loaded)
				ready = boundary + 1;
			return true;
		}
		// Both PCs may leave the screen from `boundary` on.
		void open(u32 boundary) noexcept
		{
			open_at = boundary;
		}
		// The other PC's ready index for this screen is above this one.
		u32 from() const noexcept
		{
			return first > one_screen ? first - one_screen : 0;
		}
		// The answer for tick `index` when it runs again. A corrected press can bring up a screen that no fresh boundary has
		// seen: it is held, because no screen opens within the lag of its start.
		bool held(u32 index, u32 segment, screen seen) const noexcept
		{
			return seen != screen::other && peer_segment >= segment && !(open_at && index >= open_at && same(index));
		}
	};
} // namespace pbd::exit_gate_rule
