#include "Emu/PBD/core/practice/pbd_throw_break_record.h"

namespace pbd::throw_break
{
	std::optional<lookahead_setting> read_record(const pbd::json::json_value* field)
	{
		using pbd::json::json_kind;
		lookahead_setting out;
		if (!field)
			return out;
		if (field->kind != json_kind::object)
			return std::nullopt;
		for (const auto& [name, value] : field->fields)
		{
			if (name == "version" || name == "left" || name == "right")
				continue;
			if (name != "techRolls" || value.kind != json_kind::boolean || !value.truth)
				return std::nullopt;
			out.tech_rolls = true;
		}
		u32 version = 0;
		if (!pbd::json::number32(field->find("version"), record_version, record_version, version) ||
			!pbd::json::number32(field->find("left"), 0, max_lookahead, out.lookahead[0]) ||
			!pbd::json::number32(field->find("right"), 0, max_lookahead, out.lookahead[1]) || !out.any())
			return std::nullopt;
		return out;
	}
} // namespace pbd::throw_break
