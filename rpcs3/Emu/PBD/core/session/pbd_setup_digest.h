#pragma once

// SYS-DATA and each player record's copy of it feed fight state, so the start digest includes them and mismatched saves
// are caught before the first game.

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"

namespace pbd::setup_digest
{
	using u32 = std::uint32_t;
	using u8 = std::uint8_t;

	inline constexpr u32 save_image = pbd::supported_game::save_image;
	inline constexpr u32 save_size = 0x218c0;
	inline constexpr u32 records = game_address::setup_records;
	inline constexpr u32 record_stride = 0x431b0;
	// Offset of the save copy inside a record.
	inline constexpr u32 record_save = 0x10;

	// Offsets into the save image, end exclusive.
	struct span
	{
		u32 begin, end;
	};

	// Exclude the host-derived creation stamp (also used in the CN<stamp> save folder) and its 176-byte derived block.
	inline constexpr std::array<span, 2> creation{{{0x2d14, 0x2d30}, {0x1d8c0, 0x1d970}}};
	// Each player's own Sound Options span, which both records leave out so different sound settings still pair.
	inline constexpr span sound{0x0a, 0x0f};
	// The profile's four-byte balance word is each player's own, like the sound settings, so peer setup agreement leaves
	// it out of every copy. The profile size before it and the name after it remain covered.
	inline constexpr span balance_word{0x408, 0x40c};

	struct parts
	{
		u32 save = 0, record0 = 0, record1 = 0;
		// False when any chunk could not be read. Such a digest says nothing about this PC's setup, so a session start
		// refuses it (setup_unreadable_guard) instead of comparing it.
		bool complete = true;
	};

	// The digest of [address, address + size) except the skipped spans (offsets relative to `skip_base`). An unreadable
	// chunk clears `complete` and hashes as 0xee bytes, so the logged values of two PCs stay comparable.
	template <class Read>
	u32 hash_range(Read&& read, u32 address, u32 size, std::span<const span> skip, u32 skip_base, bool& complete)
	{
		fnv1a32 digest;
		std::array<u8, 4096> chunk{};
		for (u32 offset = 0; offset < size; offset += static_cast<u32>(chunk.size()))
		{
			const u32 count = std::min<u32>(static_cast<u32>(chunk.size()), size - offset);
			const bool readable = read(address + offset, std::span<u8>(chunk.data(), count));
			complete = complete && readable;
			for (u32 i = 0; i < count; i++)
			{
				const u32 at = offset + i;
				if (std::any_of(skip.begin(), skip.end(), [&](const span& s)
						{
							return at >= skip_base + s.begin && at < skip_base + s.end;
						}))
					continue;
				digest.add_byte(readable ? chunk[i] : u8{0xee});
			}
		}
		return digest.value();
	}

	// `read(address, bytes)` fills `bytes` from guest memory and returns false when it cannot.
	template <class Read>
	parts digest(Read&& read)
	{
		constexpr std::array<span, 4> skip{creation[0], creation[1], sound, balance_word};
		parts out;
		out.save = hash_range(read, save_image, save_size, skip, 0, out.complete);
		out.record0 = hash_range(read, records, record_stride, skip, record_save, out.complete);
		out.record1 = hash_range(read, records + record_stride, record_stride, skip, record_save, out.complete);
		return out;
	}

	// The first segment combines game state, save data and the effective code target in one word. A mismatch
	// cannot tell us which part differed or whether running setup again would help.
	constexpr std::optional<u32> start_state(u32 segment, const parts& setup, std::string_view target) noexcept
	{
		if (!setup.complete)
			return {};
		fnv1a32 digest{segment};
		digest.add_word(setup.save);
		digest.add_word(setup.record0);
		digest.add_word(setup.record1);
		fnv1a32 target_digest;
		for (const char c : target)
			target_digest.add_byte(static_cast<u8>(c));
		digest.add_word(target_digest.value());
		return digest.value();
	}

	inline constexpr const char* start_state_mismatch = "session_start_state_mismatch";
	constexpr const char* segment_mismatch_guard(u32 key)
	{
		return key == 1 ? start_state_mismatch : "session_segment_state_mismatch";
	}

	inline constexpr const char* setup_refusal = "The two players' setups differ; both need to run the setup again.";

	// What a player whose processor cannot run the shared code target reads instead: no setup changes that.
	inline constexpr const char* processor_refusal = "This processor can't run PROJECT BACKDASH. It needs AVX2 and FMA3.";

	// The guard a peer session ends with at its start when its own setup digest is incomplete, and what the player reads.
	inline constexpr const char* setup_unreadable_guard = "session_setup_unreadable";
	inline constexpr const char* setup_unreadable_refusal = "This PC's game setup could not be read; run the setup again.";
} // namespace pbd::setup_digest
