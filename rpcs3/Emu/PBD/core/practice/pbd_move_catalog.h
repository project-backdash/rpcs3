#pragma once

#include "Emu/PBD/core/practice/pbd_move_data.h"
#include "Emu/PBD/core/practice/pbd_practice_frame_calculator.h"
#include "Emu/PBD/core/practice/pbd_practice_reference.h"
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

// How Practice reads a loaded character's move list, and what each reader answers: docs/design/move-list-reader.md.
namespace pbd::move_list
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;

	struct entry
	{
		u32 id = 0;
		std::u16string name, notation;
		u32 command_id = 0, variants = 0;
		u32 conditions = 0, execution = 0;
	};
	// A titled descriptor without commands: a category of the stock list, shown before entries[position].
	struct header
	{
		u32 position = 0;
		std::u16string name;
		bool operator==(const header&) const = default;
	};
	struct catalog
	{
		u32 character = 0, bank = 0;
		std::vector<entry> entries;
		std::vector<header> headers;
	};
	struct command
	{
		u32 id = 0, record = 0;
		std::array<u32, 3> header{};
		std::uint16_t kind = 0;
		// The stock six-byte demonstration records, in guest halfword order. The executor interprets their flags.
		std::vector<std::array<std::uint16_t, 3>> samples;
	};
	template <class Half>
	std::optional<std::u16string> text(u32 address, Half half)
	{
		if (!move_data::fits(address, 256, 2, 256) || (address & 1))
			return {};
		std::u16string out;
		bool trailing = false;
		for (u32 index = 0; index < 256; ++index)
		{
			const u32 value = half(address + index * 2);
			if (value > 0xffff)
				return {};
			if (!value)
				return trailing ? std::nullopt : std::optional<std::u16string>(out);
			if (trailing ? value < 0xdc00 || value > 0xdfff : value >= 0xdc00 && value <= 0xdfff)
				return {};
			trailing = value >= 0xd800 && value <= 0xdbff;
			out.push_back(static_cast<char16_t>(value));
		}
		return {};
	}
	namespace detail
	{
		// The tables the move list's commands are read from.
		struct command_tables
		{
			u32 ids = 0, id_count = 0, records = 0, record_count = 0, samples = 0, sample_count = 0;
			bool operator==(const command_tables&) const = default;
			bool valid() const noexcept
			{
				return move_data::fits(ids, id_count, 2, 65536) && move_data::fits(records, record_count, list_command_field::bytes, 8192) &&
				       move_data::fits(samples, sample_count, moveset_field::command_sample_bytes, 262144);
			}
			// Whether `count` samples, at most 4096, can lie at `address` in the table of samples.
			bool holds(u32 address, u32 count) const noexcept
			{
				constexpr u32 bytes = moveset_field::command_sample_bytes;
				return move_data::fits(address, count, bytes, 4096) && !(address & 1) && address >= samples && (address - samples) % bytes == 0 &&
				       u64{address} + u64{count} * bytes <= u64{samples} + u64{sample_count} * bytes;
			}
		};
		template <class Word>
		command_tables read_command_tables(u32 bank, Word word)
		{
			return {word(bank + moveset_field::command_ids), word(bank + moveset_field::command_ids + 4),
				word(bank + moveset_field::commands), word(bank + moveset_field::commands + 4),
				word(bank + moveset_field::command_samples), word(bank + moveset_field::command_samples + 4)};
		}
	} // namespace detail
	template <class Word, class Half>
	std::optional<command> read_command(u32 bank, u32 id, Word word, Half half)
	{
		if (!move_data::moveset_address(bank))
			return {};
		const auto tables = detail::read_command_tables(bank, word);
		if (!tables.valid() || id >= tables.id_count)
			return {};
		const u32 slot = half(tables.ids + id * 2);
		if (slot >= tables.record_count)
			return {};
		const u32 record = tables.records + slot * list_command_field::bytes;
		const u32 samples = half(record + list_command_field::sample_count), data = word(record + list_command_field::samples);
		if (!tables.holds(data, samples))
			return {};
		command out;
		out.id = id;
		out.record = slot;
		for (u32 at = 0; at < 3; ++at)
			out.header[at] = word(record + list_command_field::header + at * 4);
		const u32 kind = half(record + list_command_field::kind);
		if (kind > 0xffff)
			return {};
		out.kind = static_cast<std::uint16_t>(kind);
		out.samples.reserve(samples);
		for (u32 at = 0; at < samples; ++at)
		{
			std::array<std::uint16_t, 3> sample{};
			for (u32 field = 0; field < 3; ++field)
			{
				const u32 value = half(data + at * moveset_field::command_sample_bytes + field * 2);
				if (value > 0xffff)
					return {};
				sample[field] = static_cast<std::uint16_t>(value);
			}
			out.samples.push_back(sample);
		}
		if (tables != detail::read_command_tables(bank, word) || slot != half(tables.ids + id * 2) ||
			data != word(record + list_command_field::samples) || samples != half(record + list_command_field::sample_count))
			return {};
		return out;
	}
	template <class Word, class Half>
	std::optional<catalog> read_catalog(u32 bank, u32 character, Word word, Half half)
	{
		if (!move_data::moveset_address(bank) || character >= 64)
			return {};
		const u32 table = word(bank + moveset_field::move_list), count = word(bank + moveset_field::move_list_count);
		const u32 commands = word(bank + moveset_field::command_ids + 4);
		if (!move_data::fits(table, count, list_row_field::bytes, 4096) || !commands || commands > 65536)
			return {};
		catalog out;
		out.character = character;
		out.bank = bank;
		for (u32 id = 0; id < count; ++id)
		{
			const u32 record = table + id * list_row_field::bytes;
			const u32 command_id = half(record + list_row_field::command), variants = half(record + list_row_field::variants);
			if (command_id == 0xffff)
			{
				// A row without commands titles the moves after it, when it has a readable title; one without is skipped.
				if (const auto title = text(word(record + list_row_field::name), half); title && !title->empty())
					out.headers.push_back({static_cast<u32>(out.entries.size()), *title});
				continue;
			}
			if (command_id >= commands || variants > 255 || u64{command_id} + variants >= commands)
				return {};
			for (u32 variant = 0; variant <= variants; ++variant)
				if (!read_command(bank, command_id + variant, word, half))
					return {};
			const auto name = text(word(record + list_row_field::name), half), notation = text(word(record + list_row_field::notation), half);
			if (!name || !notation)
				return {};
			const u32 conditions = half(record + list_row_field::conditions), execution = half(record + list_row_field::execution);
			if (conditions > 0xffff || execution > 0xffff)
				return {};
			if (!name->empty())
				out.entries.push_back({id, *name, *notation, command_id, variants, conditions, execution});
		}
		if (table != word(bank + moveset_field::move_list) || count != word(bank + moveset_field::move_list_count) ||
			commands != word(bank + moveset_field::command_ids + 4))
			return {};
		return out;
	}
	namespace detail
	{
		// Whether a reaction's timing is what its cancels say in spite of its properties. That was checked for these alone:
		// a fighter holding an input acted on the frame the cancels give.
		template <class Word, class Half>
		bool keeps_timing(u32 bank, u32 at, Word word, Half half)
		{
			if (!at)
				return true;
			u32 previous = 0;
			for (unsigned index = 0; index < 4; ++index, at += property_field::bytes)
			{
				if (!move_data::contains(bank, move_data::properties, at, word))
					return false;
				const u32 frame = half(at + property_field::frame), id = half(at + property_field::id), value = word(at + property_field::value);
				if (!frame)
					return !id && !value;
				if (frame <= previous)
					return false;
				previous = frame;
				if (!((id == 0x8066 && (frame == 10 || frame == 13) && value == 0x00010000) ||
						(id == 0x814a && frame == 1 && value == 0x04020000) ||
						(id == 0x814d && frame == 3 && value == 0x01100000)))
					return false;
			}
			return false;
		}
		// Whether the cancel's extra word is the plain one.
		template <class Word>
		bool enters_plainly(u32 bank, u32 cancel, Word word)
		{
			const u32 extra = word(cancel + cancel_field::extra);
			return move_data::contains(bank, move_data::extras, extra, word) && word(extra) == move_data::plain_entry;
		}
		// Whether a requirement list asks for nothing.
		template <class Word, class Half>
		bool asks_nothing(u32 bank, u32 list, Word word, Half half)
		{
			for (unsigned index = 0; index < 8; ++index, list += moveset_field::requirement_bytes)
			{
				if (!move_data::contains(bank, move_data::requirements, list, word))
					return false;
				const u32 id = half(list);
				if (id == move_data::requirement_end)
					return true;
				if (id != 0)
					return false;
			}
			return false;
		}

		// The frame on which a move ends without input, and the target it leads to.
		struct move_exit
		{
			u32 frame = 0, target = 0;
		};
		// The move's own end, or its first cancel that takes neither input nor a condition, whichever comes first.
		template <class Word, class Half>
		std::optional<move_exit> exit_without_input(u32 bank, u32 allocation, Word word, Half half)
		{
			const u32 length = half(allocation + move_field::length);
			if (!length || length > 32767)
				return {};
			move_exit automatic;
			u32 command = word(allocation + move_field::cancels);
			for (unsigned index = 0; index < 512; ++index, command += cancel_field::bytes)
			{
				if (!move_data::is_cancel(bank, command, word))
					return {};
				const u32 input = word(command);
				if (input == move_data::end_input)
				{
					const u32 first = half(command + cancel_field::first), end = first ? (std::min)(first, length) : length;
					if (automatic.frame && automatic.frame < end)
						return automatic;
					return move_exit{end, half(command + cancel_field::target)};
				}
				if (input || half(command + cancel_field::option) != (move_data::option_taken | move_data::option_unread))
					continue;
				const u32 first = half(command + cancel_field::first);
				if (!first || first > half(command + cancel_field::last) || (automatic.frame && automatic.frame <= first))
					continue;
				if (enters_plainly(bank, command, word) && asks_nothing(bank, word(command + cancel_field::requirements), word, half))
					automatic = {first, half(command + cancel_field::target)};
			}
			return {};
		}
	} // namespace detail

	// The cursor at which a move's fighter can act again, following input-free transitions within its bank. Conditional
	// and input commands are ignored; an end other than standing or crouching, a long chain or malformed data gives nothing.
	template <class Word, class Half>
	std::optional<u32> actionable(u32 bank, u32 allocation, Word word, Half half)
	{
		if (!move_data::moveset_address(bank))
			return {};
		u32 total = 0;
		for (unsigned depth = 0; depth < 4; ++depth)
		{
			if (!move_data::contains(bank, move_data::moves, allocation, word))
				return {};
			const auto end = detail::exit_without_input(bank, allocation, word, half);
			if (!end)
				return {};
			total += end->frame;
			if (total > 32767)
				return {};
			if (move_data::stance_of(bank, end->target, word))
				return total;
			if (end->target >= move_data::first_alias)
				return {};
			allocation = move_data::target_move(bank, end->target, word);
		}
		return {};
	}

	namespace detail
	{
		// The last cancel of an attack, or of the standing reaction to one, when nothing before it makes the move's end
		// depend on the fight; otherwise nothing.
		template <class Word, class Half>
		pbd::practice::reference::terminal read_terminal(u32 bank, u32 move, bool reaction, Word word, Half half)
		{
			if (!move_data::contains(bank, move_data::moves, move, word) || (reaction && word(move + move_field::hit_level) != 0))
				return {};
			const u32 properties = word(move + move_field::properties);
			if (reaction ? !keeps_timing(bank, properties, word, half) : properties != 0)
				return {};
			// Ordinary standing reactions can contain early input tests, which show as cancels without input.
			const auto input_test = [&](u32 command)
			{
				const u32 extra = word(command + cancel_field::extra), option = half(command + cancel_field::option);
				if (!move_data::contains(bank, move_data::extras, extra, word))
					return false;
				const u32 entry = word(extra);
				return (entry == move_data::plain_entry || entry == 0x2400) &&
				       (option == move_data::option_unread || option == (move_data::option_taken | move_data::option_unread));
			};
			u32 command = word(move + move_field::cancels);
			for (unsigned index = 0; index < 256; ++index, command += cancel_field::bytes)
			{
				if (!move_data::is_cancel(bank, command, word))
					return {};
				const u32 input = word(command);
				if (input == move_data::end_input)
				{
					// The option word of an ordinary move's last cancel.
					constexpr u32 plain_end = 0x50;
					if (!enters_plainly(bank, command, word) || half(command + cancel_field::option) != plain_end)
						return {};
					const u32 first = half(command + cancel_field::first), last = half(command + cancel_field::last);
					const u32 length = half(move + move_field::length);
					if (!first || first > last || first > length || length > 32767)
						return {};
					return {first, last, half(command + cancel_field::target), true};
				}
				if (half(command) >= move_data::cancel_end)
					return {};
				if (reaction ? input != 0 || !input_test(command) : input == 0)
					return {};
			}
			return {};
		}
	} // namespace detail

	// Reads the loaded move bank only: no guest code is called, and no guest state or random number is changed. Reactions
	// that depend on a condition, moves that do not end in an ordinary stance and properties with an unknown effect on the
	// timing stay unavailable.
	template <class Word, class Half>
	pbd::practice::reference::result read_timing(u32 bank, u32 allocation, Word word, Half half)
	{
		if (!move_data::moveset_address(bank) || !move_data::contains(bank, move_data::moves, allocation, word))
			return {};
		const u32 first = half(allocation + move_field::attack_first), last = half(allocation + move_field::attack_last);
		const u32 length = half(allocation + move_field::length);
		const pbd::practice::reference::move attack{first, last, length, pbd::practice::frames::attack_window(first, last, length),
			word(allocation + move_field::properties) == 0, detail::read_terminal(bank, allocation, false, word, half)};
		pbd::practice::reference::terminal block, hit;
		const u32 contact = word(allocation + move_field::contact_group);
		if (move_data::contains(bank, move_data::contact_groups, contact, word))
		{
			const u32 requirement = word(contact), record = word(contact + moveset_field::group_result);
			const bool always = move_data::contains(bank, move_data::requirements, requirement, word) &&
			                    half(requirement) == move_data::requirement_end && half(requirement + 2) == 0;
			if (always && move_data::contains(bank, move_data::contact_records, record, word))
			{
				const auto reaction = [&](u32 number)
				{
					const u32 move = number < move_data::first_alias ? move_data::target_move(bank, number, word) : 0;
					return move ? detail::read_terminal(bank, move, true, word, half) : pbd::practice::reference::terminal{};
				};
				block = reaction(half(record + moveset_field::record_block_move));
				hit = reaction(half(record + moveset_field::record_hit_move));
			}
		}
		auto out = pbd::practice::reference::calculate(attack, block, hit);
		out.allocation = allocation;
		return out;
	}

	struct queued_reading
	{
		u32 cursor = 1;
		pbd::practice::frames::readiness_reading readiness;
	};
} // namespace pbd::move_list
