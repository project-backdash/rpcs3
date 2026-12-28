#pragma once

// Parses the address-list settings for the points the emulator observes, before guest state is loaded.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pbd::fn_hook
{
	// Unbound games and watchers receive the checked seed at binding.
	template <typename Environment, typename Paths>
	bool stage_sync_seed_missing(bool seeded, Environment read, Paths path)
	{
		return !seeded && !(read("PBD_SESSION") == "1" &&
							  ((read("PBD_SPECTATOR_STANDBY") == "1" && path("PBD_SPECTATOR_CHANNEL").is_absolute()) ||
								  (read("PBD_PREPARE_FOR") == "lobby" && path("PBD_MATCH_STANDBY_CHANNEL").is_absolute())));
	}

	struct address_parse_result
	{
		std::vector<std::uint32_t> values;
		std::vector<std::string> errors;
	};

	address_parse_result parse_hook_addresses(std::string_view name, std::string_view text);

	// Half-open, file-backed executable LOAD ranges from the actual main ELF (including savestate boots).
	inline bool address_in_code(std::uint32_t address, const std::vector<std::pair<std::uint32_t, std::uint32_t>>& ranges)
	{
		return !(address & 3) && std::any_of(ranges.begin(), ranges.end(), [address](const auto& range)
									 {
										 return address >= range.first && static_cast<std::uint64_t>(address) + 4 <= range.second;
									 });
	}
} // namespace pbd::fn_hook
