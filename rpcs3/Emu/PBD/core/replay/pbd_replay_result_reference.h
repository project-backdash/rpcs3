#pragma once

#include "Emu/PBD/core/replay/pbd_replay_carry_types.h"
#include "Emu/PBD/core/replay/pbd_replay_resource_reference.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

namespace pbd::replay_result
{
	using replay_carry::result_kind;

	struct member_spec
	{
		std::uint32_t catalog_offset = 0, stride = 0, word_offset = 0;
	};
	constexpr member_spec member(result_kind kind) noexcept
	{
		if (kind == result_kind::command_group)
			return {moveset_field::groups_catalog, moveset_field::group_bytes, moveset_field::group_result};
		if (kind == result_kind::record_entry)
			return {moveset_field::records_catalog, moveset_field::record_bytes, moveset_field::record_result};
		return {};
	}
	constexpr bool valid_catalog(result_kind kind, replay_resource::catalog table) noexcept
	{
		const auto spec = member(kind);
		return spec.stride && table.start && !(table.start & 3) && table.count && table.count <= 0x100000 &&
		       std::uint64_t{table.start} + std::uint64_t{table.count} * spec.stride == table.next;
	}
	constexpr std::optional<std::uint32_t> resolve_word(
		replay_carry::reaction_result_ref saved, replay_resource::catalog table, std::uint16_t loaded_style) noexcept
	{
		if (saved.kind == result_kind::none)
			return !saved.index && !saved.bank_style ? std::optional<std::uint32_t>{0} : std::nullopt;
		if (!valid_catalog(saved.kind, table) || saved.index >= table.count || saved.bank_style != loaded_style ||
			saved.base != replay_bank_offset::base_kind::opposing)
			return {};
		const auto spec = member(saved.kind);
		const auto address = std::uint64_t{table.start} + std::uint64_t{saved.index} * spec.stride + spec.word_offset;
		return address + 4 <= table.next && address <= 0xfffffffc ?
		           std::optional<std::uint32_t>{static_cast<std::uint32_t>(address)} :
		           std::nullopt;
	}
	constexpr std::optional<std::uint32_t> resolve_prefix(replay_carry::reaction_result_ref saved, std::uint32_t bank,
		replay_resource::catalog records, std::uint16_t loaded_style) noexcept
	{
		const auto base = std::uint64_t{bank} + moveset_field::payload;
		const auto address = base + saved.index;
		if (saved.kind != result_kind::data_prefix || saved.bank_style != loaded_style || !bank || (bank & 3) || (saved.index & 3) ||
			saved.base != replay_bank_offset::base_kind::opposing || !valid_catalog(result_kind::record_entry, records) ||
			base > records.start || address + 4 > records.start)
			return {};
		return static_cast<std::uint32_t>(address);
	}
	// A bank offset keeps a word that no loaded member or prefix offset names, relative to a bank or the executable.
	constexpr std::optional<std::uint32_t> resolve_bank_offset(
		replay_carry::reaction_result_ref saved, replay_bank_offset::banks loaded) noexcept
	{
		if (saved.kind != result_kind::bank_offset)
			return {};
		return replay_bank_offset::resolve(
			{saved.base, saved.index, saved.bank_style}, loaded, replay_bank_offset::result_alignment);
	}
} // namespace pbd::replay_result
