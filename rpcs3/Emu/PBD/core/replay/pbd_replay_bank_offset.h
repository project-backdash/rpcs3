#pragma once

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// A retained pointer written back as an offset from a COM image or an executable table, constrained by the current
// image bounds and style.
namespace pbd::replay_bank_offset
{
	enum class base_kind : std::uint32_t
	{
		opposing,
		own,
		executable,
		stock_left,
		stock_right
	};
	struct reference
	{
		base_kind base = base_kind::opposing;
		std::uint32_t byte_offset = 0;
		std::uint16_t bank_style = 0;
	};
	// A slot's verified COM bank and the style loaded into it. A base of 0 means the slot has no readable bank.
	struct bank
	{
		std::uint32_t base = 0;
		std::uint16_t style = 0;
		std::uint32_t image_end = 0;
	};
	struct banks
	{
		bank opposing, own;
		std::array<bank, 2> stock{};
		// The actor's current cursor or result in a fully readable fixed slot. Never taken from a file offset.
		std::uint32_t retained = 0;
	};

	// A reaction cursor can point at a run of 8 halfwords inside this table of the executable.
	inline constexpr std::uint32_t executable_table = game_address::executable_table;
	inline constexpr std::uint32_t executable_table_bytes = 0x20;
	// The game loads the fixed COM images max_bank_span bytes apart. Each image ends before its motion archive.
	inline constexpr std::array<std::uint32_t, 2> stock_slots = {0x2162df00, 0x216b8180};
	inline constexpr std::uint32_t max_bank_span = 0x8a280;
	// The reaction cursor walks halfwords; the reaction result is a 32-bit pointer.
	inline constexpr std::uint32_t cursor_alignment = 2;
	inline constexpr std::uint32_t result_alignment = 4;

	// A mirror match loads one image, into the left slot, and both fighters use it. The right slot is unused: it keeps the
	// image of the pairing before, or nothing in a freshly started game. The fighters can still hold addresses into it from
	// that pairing. Every frame's hash covers those addresses, so playback has to restore them exactly, but the match does
	// not depend on what they point to. The whole slot therefore counts, under the style both fighters use.
	// The style-copying fighter shares that image too when it takes its opponent's style, with a small alternate image active.
	constexpr bank unused_right_slot(bank one, bank other) noexcept
	{
		if (!one.base || !other.base || one.style != other.style || one.base == stock_slots[1] || other.base == stock_slots[1] ||
			(one.base != stock_slots[0] && other.base != stock_slots[0]))
			return {};
		return {stock_slots[1], one.style, stock_slots[1] + max_bank_span};
	}

	constexpr std::string_view name(base_kind base) noexcept
	{
		switch (base)
		{
		case base_kind::opposing: return "opposing";
		case base_kind::own: return "own";
		case base_kind::executable: return "executable";
		case base_kind::stock_left: return "stockLeft";
		case base_kind::stock_right: return "stockRight";
		}
		return {};
	}

	inline constexpr std::array com_bases{base_kind::opposing, base_kind::own, base_kind::stock_left, base_kind::stock_right};

	constexpr std::optional<base_kind> parse_base(std::string_view text) noexcept
	{
		for (const auto base : com_bases)
			if (text == name(base))
				return base;
		return text == name(base_kind::executable) ? std::optional{base_kind::executable} : std::nullopt;
	}

	// The bounds that hold whatever is loaded: the alignment, the span of a slot and the size of the executable table.
	constexpr bool valid(reference ref, std::uint32_t alignment) noexcept
	{
		if ((alignment != cursor_alignment && alignment != result_alignment) || ref.byte_offset % alignment)
			return false;
		if (ref.base == base_kind::executable)
			return !ref.bank_style && ref.byte_offset < executable_table_bytes;
		if (ref.base == base_kind::stock_left || ref.base == base_kind::stock_right)
			return ref.byte_offset >= moveset_field::payload && ref.byte_offset < max_bank_span;
		return (ref.base == base_kind::opposing || ref.base == base_kind::own) && ref.byte_offset < max_bank_span;
	}

	// The loaded image ends before the motion archive. Also stop at the other slot if it begins sooner.
	constexpr std::uint32_t span(bank slot, bank other) noexcept
	{
		if (slot.image_end <= slot.base || std::uint64_t{slot.image_end} > std::uint64_t{slot.base} + max_bank_span)
			return 0;
		const auto bytes = slot.image_end - slot.base;
		return other.base > slot.base && other.base - slot.base < bytes ? other.base - slot.base : bytes;
	}

	constexpr bank image_at(const banks& loaded, base_kind base) noexcept
	{
		switch (base)
		{
		case base_kind::opposing: return loaded.opposing;
		case base_kind::own: return loaded.own;
		case base_kind::stock_left: return loaded.stock[0].base == stock_slots[0] ? loaded.stock[0] : bank{};
		case base_kind::stock_right: return loaded.stock[1].base == stock_slots[1] ? loaded.stock[1] : bank{};
		default: return {};
		}
	}

	// Which fixed slot must be checked for readability before keeping the actor's word past the current image.
	constexpr std::uint32_t retained_slot(const banks& loaded, std::uint32_t address, std::uint32_t alignment) noexcept
	{
		for (const auto base : {base_kind::stock_left, base_kind::stock_right})
		{
			const bank slot = image_at(loaded, base);
			if (slot.base && std::uint64_t{address} + alignment > slot.image_end &&
				valid({base, address - slot.base, slot.style}, alignment))
				return slot.base;
		}
		return 0;
	}

	constexpr std::optional<std::uint32_t> resolve(reference ref, const banks& loaded, std::uint32_t alignment) noexcept
	{
		if (!valid(ref, alignment))
			return std::nullopt;
		if (ref.base == base_kind::executable)
			return executable_table + ref.byte_offset;
		bank slot = image_at(loaded, ref.base);
		// A shorter style can leave a reaction pointing past the new image. On playback the checked actor records
		// go in first. Only the word already there may reach into the rest of the readable fixed slot.
		const auto reach = alignment == cursor_alignment ? cursor_alignment : moveset_field::record_bytes;
		if ((ref.base == base_kind::stock_left || ref.base == base_kind::stock_right) && slot.base && span(slot, {}) &&
			loaded.retained == slot.base + ref.byte_offset && ref.byte_offset <= max_bank_span - reach)
			slot.image_end = slot.base + max_bank_span;
		std::uint32_t bytes = span(slot, {});
		for (const auto base : com_bases)
			bytes = std::min(bytes, span(slot, image_at(loaded, base)));
		if (!slot.base || slot.base % alignment || slot.style != ref.bank_style ||
			std::uint64_t{ref.byte_offset} + alignment > bytes ||
			std::uint64_t{slot.base} + ref.byte_offset > 0xffffffffu)
			return std::nullopt;
		return slot.base + ref.byte_offset;
	}

	// The opposing slot is tried first, as the game's writers aim the cursor and the result at the opponent's bank.
	constexpr std::optional<reference> identify(std::uint32_t address, const banks& loaded, std::uint32_t alignment) noexcept
	{
		for (const auto base : com_bases)
		{
			const bank slot = image_at(loaded, base);
			if (!slot.base || address < slot.base)
				continue;
			const reference ref{base, address - slot.base, slot.style};
			if (resolve(ref, loaded, alignment) == address)
				return ref;
		}
		if (address < executable_table || address - executable_table >= executable_table_bytes)
			return std::nullopt;
		const reference ref{base_kind::executable, address - executable_table, 0};
		return resolve(ref, loaded, alignment) == address ? std::optional<reference>{ref} : std::nullopt;
	}
} // namespace pbd::replay_bank_offset
