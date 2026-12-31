#pragma once

// What one confirmed input boundary of a match looked like, and the 48 bytes that carry it: in the set channel, a
// watcher's input packets, a paired game start and a recording.

#include "Emu/PBD/core/util/pbd_bytes.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace pbd::lobby_set
{
	// Byte-exact peer sync facts, sampled on the owner at the input boundary and replaced by corrected execution.
	struct sync_facts
	{
		std::uint32_t boundary = 0, segment = 0, counter = 0, scene = 0, mask = 0, gate_hold = 0;
		std::array<std::uint64_t, 3> combat{};
		bool verified = false;
	};
	inline constexpr std::size_t sync_record_bytes = 48;
	// What a reader outside the players' games still takes for a real segment and scene, and the mask with all three hashes.
	inline constexpr std::uint32_t max_sync_segment = 255, max_sync_scene = 32, all_sync_regions = 7;
	inline constexpr std::uint32_t max_segment_base = 0xffffffffu - max_sync_segment;
	// Leave ordinary games alone. Near the limit, allow room for the next select and loads, including
	// a continuation whose first recorded input precedes the command that opened it.
	constexpr std::uint32_t stream_segment_base(std::uint32_t origin) noexcept
	{
		constexpr std::uint32_t margin = 16;
		return origin <= max_sync_segment - margin ? 0 : std::min(origin - margin, max_segment_base);
	}
	// Beside every record stand the names of its byte layout and of the facts in it. A reader refuses other names.
	inline constexpr char sync_encoding[] = "pbd-sync-facts-v1", sync_definition[] = "pbd-peer-sync-v3";
	// Whether a game can have written these facts: known regions, and a gate that is held or not.
	constexpr bool possible(const sync_facts& facts) noexcept
	{
		return facts.mask <= all_sync_regions && facts.gate_hold <= 1;
	}
	// The same for a reader outside the players' games, which holds the segment and the scene to their bounds as well.
	constexpr bool possible_outside(const sync_facts& facts) noexcept
	{
		return possible(facts) && facts.segment <= max_sync_segment && facts.scene <= max_sync_scene;
	}
	inline std::array<std::uint8_t, sync_record_bytes> sync_record(const sync_facts& facts)
	{
		using pbd::bytes::store;
		std::array<std::uint8_t, sync_record_bytes> out{};
		store(out, 0, facts.boundary);
		store(out, 4, facts.segment);
		store(out, 8, facts.counter);
		store(out, 12, facts.scene);
		store(out, 16, facts.mask);
		store(out, 20, facts.gate_hold);
		for (std::size_t region = 0; region < facts.combat.size(); ++region)
			store(out, 24 + 8 * region, facts.combat[region]);
		return out;
	}
	// The facts sync_record wrote, unverified: every reader holds them to its own bounds.
	inline sync_facts read_sync_record(std::span<const std::uint8_t, sync_record_bytes> record)
	{
		using pbd::bytes::load;
		sync_facts out;
		out.boundary = load<std::uint32_t>(record, 0);
		out.segment = load<std::uint32_t>(record, 4);
		out.counter = load<std::uint32_t>(record, 8);
		out.scene = load<std::uint32_t>(record, 12);
		out.mask = load<std::uint32_t>(record, 16);
		out.gate_hold = load<std::uint32_t>(record, 20);
		for (std::size_t region = 0; region < out.combat.size(); ++region)
			out.combat[region] = load<std::uint64_t>(record, 24 + 8 * region);
		return out;
	}
} // namespace pbd::lobby_set
