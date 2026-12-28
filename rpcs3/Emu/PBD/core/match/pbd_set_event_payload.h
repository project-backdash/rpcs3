#pragma once

#include "Emu/PBD/core/match/pbd_set_manifest.h"

#include <cstdint>
#include <string_view>

namespace pbd::set_channel
{
	// Whether `value` holds the pads of `frames` updates: 8 bytes each, in base64 for addresses without padding.
	bool pad_data(const json_value* value, std::uint32_t frames);

	// The rules an event's payload must keep. valid() leaves the numbers it read here: `stage`, `left` and `right` are the
	// picks of a game_started or a game_result.
	struct event_payload_reader
	{
		const json_value& value;
		const manifest& expected;
		std::uint32_t game = 0, stage = 0, left = 0, right = 0;
		std::uint64_t serial = 0, first = 0;

		bool valid(std::string_view type);

	private:
		bool game_number();
		bool picks();
		bool winner();
		bool game_preparing();
		bool game_result();
		bool set_ended();
		bool leave();
		bool confirmed_inputs();
	};
} // namespace pbd::set_channel
