#pragma once

#include "Emu/PBD/core/practice/pbd_throw_break_rule.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

// The two PCs may advance independently. Only a prefix whose words are final can leave the rollback window.
namespace pbd::peer_inputs
{
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;

	template <typename Usable, typename Word>
	u16 predict(u32 tick, Usable usable, Word word)
	{
		for (;;)
		{
			if (usable(tick))
				return word(tick);
			if (!tick)
				return 0;
			--tick;
		}
	}

	template <typename Usable, typename Use, typename Arrived>
	u32 first_unconfirmed(u32 from, u32 end, Usable usable, bool lookahead, Use use, Arrived arrived)
	{
		u32 unusable = from;
		while (unusable < end && usable(unusable))
			++unusable;
		return lookahead ? throw_break::first_unconfirmed(from, unusable, use, arrived) : unusable;
	}

	// A missing word need not hide a known mistake farther on, even on a row that read ahead.
	template <typename WrongAhead, typename WrongWord>
	u32 first_mispredicted(u32 from, u32 end, WrongAhead wrong_ahead, WrongWord wrong_word)
	{
		while (from < end && !wrong_ahead(from) && !wrong_word(from))
			++from;
		return from;
	}

	struct sample
	{
		u32 confirmed; // exclusive
		bool neutral = false, aligning = false, want_current = false, delay_due = false;
	};

	// Poll again after a hold. A host can end the wait or yield to the other PC and resume at the next poll.
	// Lockstep needs all possible sources before a battle update can open a new window. Loading scenes
	// inject neutral words, but can still fill the lobby window before the recovery lease expires.
	template <typename Poll, typename Ready, typename Full, typename Hold>
	bool wait(u32 index, bool lockstep, u32 limit, Poll poll, Ready ready, Full full, Hold hold)
	{
		while (const auto inputs = poll())
		{
			const auto u = inputs->confirmed;
			const bool at_limit = !lockstep && index - u >= limit;
			const bool blocked = lockstep ? ((!inputs->neutral && !(u >= index && ready())) || inputs->aligning) :
			                                (at_limit || inputs->want_current);
			if (!blocked && !inputs->delay_due && !(inputs->neutral && full(u)))
				return true;
			if (hold(at_limit))
				break;
		}
		return false;
	}

	// Arm a correction before publishing. Nothing at or beyond the mistake can be final yet.
	template <typename Correct, typename Confirm, typename Publish>
	const char* resolve(u32 index, u32 confirmed, u32 wrong, std::size_t ring, Correct correct, Confirm confirm, Publish publish)
	{
		if (wrong < index)
		{
			if (index - wrong >= ring)
				return "peer_correction_beyond_ring";
			correct(wrong);
			publish(std::min(wrong, confirmed));
		}
		else
		{
			confirm(confirmed);
			publish(confirmed);
		}
		return nullptr;
	}

	constexpr u32 corrected_end(u32 first, u32 confirmed) noexcept
	{
		return std::min(first + 1, confirmed);
	}

	// Both peers ran only the common prefix. A mistake there can no longer be replayed across the scene change.
	inline std::optional<u32> barrier(u32 here, u32 there, u32 confirmed, u32 wrong, const char*& fault)
	{
		const auto end = std::min(here, there);
		if (wrong < end)
			fault = "session_barrier_after_misprediction";
		if (wrong < end || confirmed < end)
			return std::nullopt;
		return std::max(here, there);
	}
} // namespace pbd::peer_inputs
