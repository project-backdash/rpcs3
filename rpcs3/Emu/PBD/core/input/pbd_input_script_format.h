#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace pbd::input_script
{
	// Both headers identify the same input script format, including the stored older spelling.
	inline constexpr std::array<std::string_view, 2> headers{"pbd-tape-1", "DR2026_SESSION_REPLAY 1"};
	inline constexpr bool accepts_header(std::string_view value) noexcept
	{
		return value == headers[0] || value == headers[1];
	}
	inline constexpr std::size_t maximum_legacy_bytes = 64 * 1024 * 1024;
	struct legacy_script
	{
		std::map<std::uint32_t, std::vector<std::array<std::uint32_t, 3>>> inputs;
		std::map<std::uint32_t, std::uint32_t> sync;
		const char* error = nullptr;
		std::uint32_t line = 0;
	};
	legacy_script parse_legacy(std::string_view text);
} // namespace pbd::input_script
