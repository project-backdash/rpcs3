#include "stdafx.h"
#include "pbd_replay_carry.h"
#include "pbd_replay_carry_guard.h"
#include "Emu/PBD/core/replay/pbd_replay_actor_records.h"
#include "Emu/PBD/core/replay/pbd_replay_resource_reference.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"

LOG_CHANNEL(pbd_cursor_log, "PBD_REPLAY_CURSOR");

namespace pbd::replay_carry
{
	namespace mem = pbd::replay_memory;
	using replay_resource::section_kind;
	namespace
	{
		bool reaction_cursor_context(ppu_thread& ppu, u64 generation)
		{
			constexpr std::array signatures{
				mem::com_records_load, mem::com_samples_load, mem::opponent_read, mem::reaction_advance};
			return actor_context(ppu, generation, signatures);
		}
		struct cursor_section
		{
			u32 start = 0, count = 0, stride = 0, end = 0;
		};
		bool cursor_catalog(u32 bank, section_kind kind, cursor_section& out)
		{
			if (kind != section_kind::records80 && kind != section_kind::samples16)
				return false;
			const u32 offset = kind == section_kind::records80 ? moveset_field::records_catalog : moveset_field::samples_catalog;
			out.stride = kind == section_kind::records80 ? moveset_field::record_bytes : moveset_field::sample_bytes;
			return guest_memory::read_word(bank + offset, out.start) && guest_memory::read_word(bank + offset + 4, out.count) &&
			       guest_memory::read_word(bank + offset + 8, out.end) &&
			       replay_resource::valid_catalog(kind, {out.start, out.count, out.end});
		}
		bool com_header(u32 bank)
		{
			u32 version = 0, magic = 0;
			return bank && bank <= mem::max_com_bank && guest_memory::read_word(bank + moveset_field::version, version) &&
			       guest_memory::read_word(bank + moveset_field::magic, magic) &&
			       version == moveset_field::version_value && magic == moveset_field::magic_value;
		}
		replay_bank_offset::bank com_image(u32 base, u16 style)
		{
			std::array<be_t<u32>, 2 * moveset_field::clip_pair_count> pairs{};
			if (std::uint64_t{base} + moveset_field::clip_pairs + sizeof(pairs) > 0x100000000ull ||
				!pbd::guest_memory::access(base + moveset_field::clip_pairs, pairs.data(), sizeof(pairs), false))
				return {};
			clip_pair_words words{};
			std::copy(pairs.begin(), pairs.end(), words.begin());
			const replay_bank_offset::bank bank{base, style, image_end(words)};
			if (std::uint64_t{bank.image_end} < std::uint64_t{base} + moveset_field::payload ||
				!replay_bank_offset::span(bank, {}))
				return {};
			return bank;
		}
		replay_bank_offset::bank stock_com_image(u32 slot, replay_bank_offset::bank active)
		{
			const u32 base = replay_bank_offset::stock_slots[slot];
			if (active.base == base)
				return active;
			// The style-copying fighter can select a small alternate image. The ordinary COM image for that style stays in
			// its side slot.
			be_t<u16> fighter{};
			cursor_section records, samples;
			if (!active.base || !pbd::guest_memory::access(mem::actors + mem::actor_stride * slot + actor_field::fighter, &fighter, sizeof(fighter), false) ||
				u16{fighter} != game_address::mokujin || !com_header(base) || !cursor_catalog(base, section_kind::records80, records) ||
				!cursor_catalog(base, section_kind::samples16, samples))
				return {};
			const auto stock = com_image(base, active.style);
			if (!stock.base || records.start < base + moveset_field::payload || samples.start < base + moveset_field::payload ||
				records.end > stock.image_end || samples.end > stock.image_end)
				return {};
			return stock;
		}
		std::string_view cursor_source(const reaction_cursor_ref& ref) noexcept
		{
			return ref.kind == section_kind::bank_offset ? replay_bank_offset::name(ref.base) : replay_resource::name(ref.kind);
		}
		std::optional<u32> resolve_member(u32 side, const reaction_cursor_ref& saved)
		{
			u32 bank = 0;
			u16 style = 0;
			cursor_section section;
			if (saved.base != replay_bank_offset::base_kind::opposing || !read_opponent_com_bank(side, bank, style) ||
				!cursor_catalog(bank, saved.kind, section))
				return std::nullopt;
			return replay_resource::resolve({saved.kind, saved.index, saved.byte_offset, saved.bank_style},
				{section.start, section.count, section.end}, style);
		}
		bool resolve_cursor(u32 side, const reaction_cursor_ref& saved, u32& address)
		{
			address = 0;
			if (saved.kind == section_kind::none)
				return !saved.index && !saved.byte_offset && !saved.bank_style &&
				       saved.base == replay_bank_offset::base_kind::opposing;
			std::optional<u32> resolved;
			if (saved.kind != section_kind::bank_offset)
				resolved = resolve_member(side, saved);
			else if (!saved.index)
				resolved = replay_bank_offset::resolve({saved.base, saved.byte_offset, saved.bank_style},
					read_bank_bases(side, actor_field::reaction_cursor), replay_bank_offset::cursor_alignment);
			if (!resolved)
				return false;
			be_t<u16> mapped{};
			address = *resolved;
			return pbd::guest_memory::access(address, &mapped, sizeof(mapped), false);
		}
		// A member of the opponent's records or samples keeps that form; any other word is carried as a bank offset.
		bool identify_cursor(u32 side, reaction_cursor_ref& out)
		{
			out = {};
			u32 address = 0, bank = 0;
			u16 style = 0;
			if (!guest_memory::read_word(mem::actors + mem::actor_stride * side + actor_field::reaction_cursor, address))
			{
				pbd_cursor_log.error("Reaction cursor unreadable (side %u)", side);
				return false;
			}
			if (!address)
				return true;
			// The initializer has not connected the actors yet. The opposing slot's verified bank
			// identifies the retained cursor independently of that temporary actor link.
			if (!read_opponent_com_bank(side, bank, style))
			{
				pbd_cursor_log.error("Opposing COM bank unreadable for cursor 0x%08x (side %u)", address, side);
				return false;
			}
			reaction_cursor_ref member;
			for (const auto kind : {section_kind::records80, section_kind::samples16})
			{
				cursor_section section;
				if (!cursor_catalog(bank, kind, section))
				{
					pbd_cursor_log.error("Opposing COM catalog invalid (side %u, section %s, start 0x%08x, "
										 "count %u, end 0x%08x)",
						side, replay_resource::name(kind), section.start, section.count, section.end);
					return false;
				}
				if (address >= section.start && address < section.end)
					member = {kind, (address - section.start) / section.stride, (address - section.start) % section.stride,
						style};
			}
			const auto exact = [&](const reaction_cursor_ref& ref)
			{
				u32 resolved = 0;
				return ref.kind != section_kind::none && resolve_cursor(side, ref, resolved) && resolved == address;
			};
			const auto bases = read_bank_bases(side, actor_field::reaction_cursor);
			const auto offset = replay_bank_offset::identify(address, bases, replay_bank_offset::cursor_alignment);
			if (exact(member))
				out = member;
			else if (offset && exact({section_kind::bank_offset, 0, offset->byte_offset, offset->bank_style, offset->base}))
				out = {section_kind::bank_offset, 0, offset->byte_offset, offset->bank_style, offset->base};
			else
			{
				pbd_cursor_log.error("Retained cursor 0x%08x lies in no COM bank and not in the executable table (side %u, "
									 "opposing bank 0x%08x style %u, own bank 0x%08x style %u)",
					address, side, bases.opposing.base, bases.opposing.style, bases.own.base, bases.own.style);
				return false;
			}
			pbd_cursor_log.notice("Retained cursor 0x%08x (side %u) captured as %s[%u]+0x%x style %u",
				address, side, cursor_source(out), out.index, out.byte_offset, out.bank_style);
			return true;
		}
	} // namespace
	bool read_com_bank(u32 slot, u32& bank, u16& style)
	{
		if (slot > 1)
			return false;
		const u32 actor = mem::actors + mem::actor_stride * slot;
		be_t<u16> value{};
		if (!guest_memory::read_word(actor + actor_field::moveset, bank) || !com_header(bank) ||
			!pbd::guest_memory::access(actor + actor_field::style, &value, sizeof(value), false))
			return false;
		style = value;
		return true;
	}
	bool read_opponent_com_bank(u32 side, u32& bank, u16& style)
	{
		return side <= 1 && read_com_bank(1 - side, bank, style);
	}
	replay_bank_offset::banks read_bank_bases(u32 side, u32 reaction_field)
	{
		replay_bank_offset::banks out;
		if (side > 1)
			return out;
		const auto read = [](u32 slot)
		{
			u32 base = 0;
			u16 style = 0;
			return read_com_bank(slot, base, style) ? com_image(base, style) : replay_bank_offset::bank{};
		};
		out.opposing = read(1 - side);
		out.own = read(side);
		out.stock[side] = stock_com_image(side, out.own);
		out.stock[1 - side] = stock_com_image(1 - side, out.opposing);
		const auto unused = replay_bank_offset::unused_right_slot(out.own, out.opposing);
		if (unused.base && vm::check_addr(unused.base, vm::page_readable, replay_bank_offset::max_bank_span))
			out.stock[1] = unused;
		u32 held = 0;
		if ((reaction_field == actor_field::reaction_cursor || reaction_field == actor_field::reaction_result) &&
			guest_memory::read_word(mem::actors + mem::actor_stride * side + reaction_field, held))
		{
			const auto width = reaction_field == actor_field::reaction_cursor ? replay_bank_offset::cursor_alignment : replay_bank_offset::result_alignment;
			const auto slot = replay_bank_offset::retained_slot(out, held, width);
			if (slot && vm::check_addr(slot, vm::page_readable, replay_bank_offset::max_bank_span))
				out.retained = held;
		}
		return out;
	}
	bool read_actor_reaction_cursor(ppu_thread& ppu, u64 generation, actor_reaction_cursor& out) noexcept
	{
		return logging_failure(pbd_cursor_log, "Reading the actor reaction cursors", [&]() -> bool
			{
				if (!reaction_cursor_context(ppu, generation))
					return false;
				actor_reaction_cursor sample;
				// Both sides are identified before refusing, so one game start names every cursor that cannot be carried.
				const bool left = identify_cursor(0, sample.ports[0]);
				const bool right = identify_cursor(1, sample.ports[1]);
				if (!left || !right)
					return false;
				out = sample;
				return true;
			});
	}
	bool apply_actor_reaction_cursor(ppu_thread& ppu, u64 generation, const actor_reaction_cursor& saved) noexcept
	{
		return logging_failure(pbd_cursor_log, "Writing the actor reaction cursors", [&]() -> bool
			{
				if (!at_game_start(ppu, generation) ||
					!reaction_cursor_context(ppu, generation))
					return false;
				std::array<u32, 2> resolved{};
				// Both current banks must resolve before writing. A game's start has not set actor+5c yet.
				for (u32 side = 0; side < 2; ++side)
					if (!resolve_cursor(side, saved.ports[side], resolved[side]))
					{
						const auto& ref = saved.ports[side];
						pbd_cursor_log.error("Saved cursor %s[%u]+0x%x style %u does not resolve in the loaded banks (side %u)",
							cursor_source(ref), ref.index, ref.byte_offset, ref.bank_style, side);
						return false;
					}
				for (u32 side = 0; side < 2; ++side)
				{
					const u32 address = mem::actors + mem::actor_stride * side + actor_field::reaction_cursor;
					be_t<u32> value = resolved[side];
					u32 observed = 0;
					if (!pbd::guest_memory::access(address, &value, sizeof(value), true) || !guest_memory::read_word(address, observed) ||
						observed != resolved[side])
					{
						pbd_cursor_log.error("Reaction cursor 0x%08x did not hold (side %u, read 0x%08x)", resolved[side], side,
							observed);
						return false;
					}
				}
				pbd_cursor_log.notice("Reaction cursors written: 0x%08x (%s), 0x%08x (%s)", resolved[0],
					cursor_source(saved.ports[0]), resolved[1], cursor_source(saved.ports[1]));
				return true;
			});
	}
} // namespace pbd::replay_carry
