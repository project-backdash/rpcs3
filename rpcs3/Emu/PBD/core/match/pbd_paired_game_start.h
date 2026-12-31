#pragma once

// The start of one game as both players' games recorded it, checked against each other before a spectator's game begins
// there: docs/design/paired-game-start.md.

#include "Emu/PBD/core/match/pbd_sync_facts.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::paired_start
{
	using value = pbd::json::json_value;

	// One recorded game start from its text, whose limits hold for a player's own record and for both sides of a paired start.
	std::optional<value> parse_start(const std::string& text);

	// The generators as a game start records them. A mode seeds the second flow generator from its own frame counter, so
	// two PCs can hold different values until the match initializer seeds it again from the agreed seed. Both captures of a
	// start come before that and nothing draws from it in between: the value has no meaning there and is recorded as zero.
	value start_generators(value captured);

	// Where two starts first differ, or nothing when they agree.
	// Fixed exceptions: host-seeded ambient sound, the asynchronous key-read check, per-boot bone roots and where the
	// stage's background people stand, which is only drawn and goes apart in two games whose fight agrees. Every other byte
	// and field must agree, also which people there are. read() leaves out the placement counts before it asks.
	std::optional<std::string> difference(const value& left, const value& right, const std::string& path = {});

	struct reading
	{
		std::optional<std::array<std::uint8_t, pbd::lobby_set::sync_record_bytes>> first_facts;
		std::string refusal;
	};

	// The refusal of a pair, with the first part of it that broke a rule.
	reading refused(std::string_view part);

	// The launcher has checked the hash of each original envelope. This checks the values of the pair and the side that was
	// `selected` from it. It never applies the other side's state and replaces none of the recorded frame counters.
	reading read(const value& pair, const value& selected,
		std::uint32_t game, std::uint32_t boundary, std::uint32_t segment, std::uint32_t first, std::string_view emulator);
} // namespace pbd::paired_start
