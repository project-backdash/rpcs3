#include "Emu/PBD/core/rollback/pbd_update_script.h"

#include "Emu/PBD/core/util/pbd_env_parse.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace pbd
{
	namespace
	{
		// A stored format header: the companion watcher profile and external scripts write these exact bytes.
		constexpr std::string_view update_script_header = "DR2026_UPDATE_TAPE 1";

		std::size_t update_fields(std::string_view line, std::array<std::string_view, 3>& fields)
		{
			std::size_t count = 0;
			while (!line.empty())
			{
				const auto start = line.find_first_not_of(" \t");
				if (start == std::string_view::npos)
					break;
				line.remove_prefix(start);
				const auto end = line.find_first_of(" \t");
				if (count == fields.size())
					throw update_script_error{"update_tape_field_count", "Too many update tape fields"};
				fields[count++] = line.substr(0, end);
				if (end == std::string_view::npos)
					break;
				line.remove_prefix(end);
			}
			return count;
		}

		std::uint64_t update_decimal(std::string_view token)
		{
			std::uint64_t value = 0;
			if (!pbd::env::parse_unsigned(token, value, UINT64_MAX, 10))
				throw update_script_error{"update_tape_number_invalid", "Update tape requires unsigned decimal integers"};
			return value;
		}
	} // namespace

	std::vector<update_inputs> parse_update_script(std::istream& input)
	{
		std::string text;
		char byte = 0;
		while (input.get(byte))
		{
			if (text.size() == update_script_max_bytes)
				throw update_script_error{"update_tape_exceeds_64kib", "Update tape exceeds 64 KiB"};
			const auto value = static_cast<unsigned char>(byte);
			if (value > 0x7e || (value < 0x20 && byte != '\t' && byte != '\r' && byte != '\n'))
				throw update_script_error{"update_tape_not_ascii", "Update tape must contain ASCII text"};
			text.push_back(byte);
		}
		if (input.bad() || (!input.eof() && input.fail()))
			throw update_script_error{"cannot_read_update_tape", "Cannot read update tape"};
		std::string_view remaining(text);
		if (pbd::env::take_line(remaining) != update_script_header)
			throw update_script_error{"update_tape_header_invalid", "Invalid update tape header"};
		std::array<std::string_view, 3> fields{};
		if (update_fields(pbd::env::take_line(remaining), fields) != 2 || fields[0] != "count")
			throw update_script_error{"update_tape_count_missing", "Expected count as the second update tape line"};
		const auto count = update_decimal(fields[1]);
		if (count < 8 || count > 1048576)
			throw update_script_error{"update_tape_count_invalid", "Update tape count must be 8..1048576"};
		std::vector<update_inputs> rows(static_cast<std::size_t>(count));
		bool found = false;
		std::size_t previous = 0;
		update_inputs current{};
		while (!remaining.empty())
		{
			auto line = pbd::env::take_line(remaining);
			line = line.substr(0, line.find('#'));
			const auto field_count = update_fields(line, fields);
			if (!field_count)
				continue;
			if (field_count != 3)
				throw update_script_error{"update_tape_row_invalid", "Expected index p1 p2 in update tape"};
			const auto index = update_decimal(fields[0]);
			const auto p1 = update_decimal(fields[1]);
			const auto p2 = update_decimal(fields[2]);
			if (index >= count)
				throw update_script_error{"update_tape_index_out_of_range", "Update tape index must be below count"};
			if (p1 > 65535 || p2 > 65535)
				throw update_script_error{"update_tape_mask_invalid", "Update tape masks must fit uint16"};
			if ((!found && index != 0) || (found && index <= previous))
				throw update_script_error{"update_tape_index_order", "Update tape indices must begin at zero and increase strictly"};
			const auto next = static_cast<std::size_t>(index);
			std::fill(rows.data() + previous, rows.data() + next, current);
			previous = next;
			current = {static_cast<std::uint16_t>(p1), static_cast<std::uint16_t>(p2)};
			found = true;
		}
		if (!found)
			throw update_script_error{"update_tape_empty", "Update tape contains no transitions"};
		if (current.p1 || current.p2)
			throw update_script_error{"update_tape_not_neutral_at_end", "Update tape must finish with both ports neutral"};
		std::fill(rows.data() + previous, rows.data() + rows.size(), current);
		return rows;
	}
} // namespace pbd
