#pragma once

// Compare recorded replay frames and the terminal score with native playback.

#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <array>
#include <cstdint>

namespace pbd::replay_difference
{
	enum class kind : std::uint8_t
	{
		none,
		coordinate, // the frame's segment, scene or counter, or its hash mask in an exact comparison
		hash,       // one of the combat hashes both masks cover
	};

	struct difference
	{
		kind what = kind::none;
		std::uint32_t region = 0; // the differing combat hash, for kind::hash

		explicit operator bool() const noexcept
		{
			return what != kind::none;
		}
	};

	// Whether both sides read the region; a marker stands for one that could not be read.
	constexpr bool both_read(std::uint64_t recorded, std::uint64_t played) noexcept
	{
		return recorded != pbd::confirmed_hash::unread_region && played != pbd::confirmed_hash::unread_region;
	}

	// The first way a played frame differs from its recorded facts: its coordinates first, then each combat hash that both
	// masks cover, in region order. The mask says which regions were hashed, nothing about the fight. A region that was not
	// read is not compared, unless `exact` asks for every hash. A
	// template, so this header needs no sync-facts type.
	template <typename Facts>
	difference find(const Facts& expected, std::uint32_t segment, std::uint32_t scene, std::uint32_t counter,
		std::uint32_t mask, const std::array<std::uint64_t, 3>& combat, bool exact = false) noexcept
	{
		if (expected.segment != segment || expected.scene != scene || expected.counter != counter ||
			(exact && expected.mask != mask))
			return {kind::coordinate};
		for (std::uint32_t region = 0; region < 3; ++region)
		{
			const bool read = both_read(expected.combat[region], combat[region]);
			if ((expected.mask & mask & (1u << region)) && (read ? expected.combat[region] != combat[region] : exact))
				return {kind::hash, region};
		}
		return {};
	}

	// The combat hash region of the flow block and random generators, what a random draw or the stage background leaves
	// behind.
	inline constexpr std::uint32_t background_region = 1;

	// Saved playback has already accepted these inputs and read this boundary. A differing digest doesn't establish
	// that the match looked different.
	constexpr bool saved_watch_plays_on(const difference& found, bool exact) noexcept
	{
		return !exact && found.what == kind::hash;
	}

	// PBD_REPLAY_EXACT asks for exact playback only when it is exactly "1".
	inline bool exact_requested(const char* value) noexcept
	{
		return value && value[0] == '1' && !value[1];
	}
	// Player builds play on through hash-only differences.
	inline bool exact_requested() noexcept
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		return exact_requested(pbd::configuration::current().find("PBD_REPLAY_EXACT"));
#else
		return false;
#endif
	}

	// The log event and refusal for the first difference from the recording.
	struct log_name
	{
		const char* event;
		const char* refusal;
	};
	struct score_outcome
	{
		const char* refusal = nullptr;
		bool differs = false;
		bool unread = false; // the observed score says nothing
	};
	// The final update has no following recorded input whose pre-state could check its result. If the game finished with
	// a readable but different score, a saved watch can report what happened without refusing its result. It has shown the
	// whole game, so a score it cannot read ends it too.
	inline score_outcome final_score_outcome(const std::array<std::uint32_t, 2>& expected,
		const std::array<std::uint32_t, 2>& observed, bool readable, bool exact) noexcept
	{
		if (!readable)
			return exact ? score_outcome{"native_replay_final_score_unavailable", false, true} : score_outcome{nullptr, false, true};
		if (observed == expected)
			return {};
		return exact ? score_outcome{"native_replay_final_score_mismatch", false} : score_outcome{nullptr, true};
	}

	inline log_name name_of(const difference& found) noexcept
	{
		if (found.what == kind::coordinate)
			return {"sync_coordinate_mismatch", "native_replay_coordinate_mismatch"};
		return {"sync_hash_mismatch", "native_replay_peer_sync_hash_mismatch"};
	}

} // namespace pbd::replay_difference
