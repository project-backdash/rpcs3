#pragma once

// The words the rows of a session are written with, beside those of core/util/pbd_json.h.

#include "Emu/PBD/core/util/pbd_json.h"
#include "Utilities/StrFmt.h"

#include <concepts>
#include <optional>
#include <string>

namespace pbd::session_runtime
{
	using pbd::json::nullable_quoted;

	inline const char* json_bool(bool value) noexcept
	{
		return value ? "true" : "false";
	}

	inline std::string number_or_null(bool present, u64 value)
	{
		return present ? fmt::format("%u", value) : "null";
	}

	template <std::unsigned_integral T>
	std::string number_or_null(const std::optional<T>& value)
	{
		return number_or_null(value.has_value(), value.value_or(0));
	}
} // namespace pbd::session_runtime
