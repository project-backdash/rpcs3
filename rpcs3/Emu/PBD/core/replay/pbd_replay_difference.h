#pragma once

// Compare recorded replay frames and the terminal score with native playback.

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <array>
#include <cstdint>

namespace pbd::replay_difference
{
	enum class kind : std::uint8_t
	{
		none,
		coordinate, // the frame's segment, scene, counter or hash mask
		hash,       // one of the combat hashes the mask covers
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

	// The first way a played frame differs from its recorded facts: its coordinates first, then each combat hash the
	// mask covers, in region order. A template, so this header needs no sync-facts type.
	template <typename Facts>
	difference find(const Facts& expected, std::uint32_t segment, std::uint32_t scene, std::uint32_t counter,
		std::uint32_t mask, const std::array<std::uint64_t, 3>& combat) noexcept
	{
		if (expected.segment != segment || expected.scene != scene || expected.counter != counter ||
			expected.mask != mask)
			return {kind::coordinate};
		for (std::uint32_t region = 0; region < 3; ++region)
			if ((mask & (1u << region)) && expected.combat[region] != combat[region])
				return {kind::hash, region};
		return {};
	}

	// The combat hash region of the flow block and random generators, what a random draw or the stage background leaves
	// behind.
	inline constexpr std::uint32_t background_region = 1;

	// Whether playback goes on through a difference only the background hash sees; `exact` holds every hash to the
	// recording.
	template <typename Facts>
	bool plays_on(const difference& found, const Facts& expected, std::uint32_t mask,
		const std::array<std::uint64_t, 3>& combat, bool exact) noexcept
	{
		if (exact || found.what != kind::hash || found.region != background_region)
			return false;
		for (std::uint32_t region = background_region + 1; region < 3; ++region)
			if ((mask & (1u << region)) && expected.combat[region] != combat[region])
				return false;
		return true;
	}

	// Saved playback has already accepted these inputs and read this boundary. A differing digest doesn't establish
	// that the match looked different. A round restore, unlike watching, still requires its previous verification.
	template <typename Facts>
	bool saved_watch_plays_on(const difference& found, const Facts& expected, std::uint32_t mask,
		const std::array<std::uint64_t, 3>& combat, bool exact, bool validating_round) noexcept
	{
		if (!exact && !validating_round && found.what == kind::hash)
			return true;
		return plays_on(found, expected, mask, combat, exact);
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
	};
	// The final update has no following recorded input whose pre-state could check its result. If the game finished with
	// a readable but different score, a saved watch can report what happened without refusing its result.
	inline score_outcome final_score_outcome(const std::array<std::uint32_t, 2>& expected,
		const std::array<std::uint32_t, 2>& observed, bool readable, bool exact) noexcept
	{
		if (!readable)
			return {"native_replay_final_score_unavailable", false};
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
