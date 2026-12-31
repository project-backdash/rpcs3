#pragma once

#include "Emu/PBD/core/practice/pbd_throw_break_rule.h"

namespace pbd::throw_break
{
	// Read the whole word before either write. A failed exit sample proves neither a change nor permission to overwrite it.
	template <typename Read, typename Write>
	const char* direction_view(port_record& record, bool entering, Read read, Write write) noexcept
	{
		const auto fields = read();
		if (!fields)
			return "throw_break_view_unreadable";
		if (entering)
			record.stock_fields = *fields;
		else if (*fields != record.view_fields)
			return "throw_break_view_changed";
		if (record.stock_fields != record.view_fields && !write(entering ? record.view_fields : record.stock_fields))
			return "throw_break_write_failed";
		record.view_written = entering;
		return nullptr;
	}
} // namespace pbd::throw_break
