#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <cstdint>
#include <optional>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// Apply the same stage-list setting on both peers at session start.
namespace pbd::stage_rule
{
	// The stage-list byte is included in the session start digest.
	inline constexpr std::uint32_t stage_list_byte = pbd::supported_game::save_image + 0x4a;
	// The table-of-contents slot that holds the session save object, and the save object's word that holds the stage-list
	// byte's address.
	inline constexpr std::uint32_t save_object_slot = pbd::supported_game::toc - 0x173c;
	inline constexpr std::uint32_t stage_list_field = 0x230;
	inline constexpr std::uint32_t stage_list_pointer = game_address::save_object + stage_list_field;
	// The stage-list bit included in session sync.
	inline constexpr std::uint8_t original_stages = 0x10;

	// Stage identifiers from the Original row.
	constexpr bool original(std::uint32_t stage) noexcept
	{
		return stage <= 0x0d || stage == 0x0f;
	}

	// Stage identifiers allowed for direct load.
	constexpr bool loadable(std::uint32_t stage) noexcept
	{
		return original(stage) || (stage >= 0x11 && stage <= 0x22) || stage == 0x25;
	}

	// The boss stage as the select lists it. The game turns it into 0x25 unless Jinpachi fights on it.
	inline constexpr std::uint32_t listed_boss_stage = 0x23, boss_stage = 0x25;

	// The stage that was played, by the number under which it can be loaded and named.
	constexpr std::uint32_t played(std::uint32_t stage) noexcept
	{
		return stage == listed_boss_stage ? boss_stage : stage;
	}

	// What the rule reads before it writes.
	struct observation
	{
		// The supported executable, with no emulator patches applied.
		bool pinned = false;
		std::uint32_t save_slot = 0, pointer = 0;
		std::uint8_t value = 0;
	};

	constexpr const char* layout_refusal(const observation& seen) noexcept
	{
		if (!seen.pinned)
			return "the executable was not verified";
		if (seen.save_slot != game_address::save_object)
			return "the save object address differs";
		if (seen.pointer != stage_list_byte)
			return "the stage list pointer differs";
		return nullptr;
	}

	// Set the stage-list bit and preserve other bits; reject unexpected state.
	constexpr std::optional<std::uint8_t> stage_list_value(const observation& seen) noexcept
	{
		if (layout_refusal(seen))
			return {};
		return static_cast<std::uint8_t>(seen.value | original_stages);
	}

	// A successful writable check promises that write completes synchronously without failure. There is no readback.
	// Writes the byte only when it lacks the bit, so one that already holds it need not be writable.
	// Returns the reason for refusal, or null on success.
	template <class Writable, class Write>
	const char* open_stages(const observation& seen, Writable&& writable, Write&& write)
	{
		const auto next = stage_list_value(seen);
		if (!next)
			return layout_refusal(seen);
		if (*next == seen.value)
			return nullptr;
		if (!writable())
			return "the stage list byte is not writable";
		write(*next);
		return nullptr;
	}
} // namespace pbd::stage_rule
