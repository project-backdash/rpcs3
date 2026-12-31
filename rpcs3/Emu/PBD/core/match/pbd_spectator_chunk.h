#pragma once

#include "Emu/PBD/core/match/pbd_lobby_set_model.h"
#include "Emu/PBD/core/util/pbd_base64.h"

#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace pbd::lobby_set
{
	// One confirmed update. The paired record already holds the local pad, including its costume slot.
	struct spectator_frame
	{
		std::array<decltype(pad_record(0)), 2> raw, applied;
		std::array<std::uint8_t, sync_record_bytes> facts;
	};

	inline spectator_frame encode_spectator_frame(const input_records& words, bool customs, const sync_facts& shown)
	{
		spectator_frame frame;
		for (std::size_t port = 0; port < words.raw.size(); ++port)
		{
			frame.raw[port] = pad_record(words.raw[port]);
			if (customs)
				frame.raw[port][2] = static_cast<std::uint8_t>(words.look_slots[port]);
			frame.applied[port] = pad_record(words.applied[port]);
		}
		frame.facts = sync_record(shown);
		return frame;
	}

	inline json_value encode_spectator_chunk(u32 game, side seat, std::size_t first_frame, std::span<const spectator_frame> frames, const auto& digest)
	{
		const auto width = pad_record(0).size();
		std::vector<std::uint8_t> local, paired, played, sync;
		local.reserve(frames.size() * width);
		paired.reserve(frames.size() * 2 * width);
		played.reserve(frames.size() * 2 * width);
		sync.reserve(frames.size() * sync_record_bytes);
		const auto add = [](auto& records, const auto& record)
		{
			records.insert(records.end(), record.begin(), record.end());
		};
		for (const auto& frame : frames)
		{
			add(local, frame.raw[seat == side::left ? 0 : 1]);
			for (const auto& pad : frame.raw)
				add(paired, pad);
			for (const auto& pad : frame.applied)
				add(played, pad);
			add(sync, frame.facts);
		}
		const auto append = [&](json_value& to, const std::vector<std::uint8_t>& part)
		{
			to.fields.emplace_back("data", json_value::string(pbd::base64::encode(part, pbd::base64::alphabet::url)));
			to.fields.emplace_back("digest", json_value::string(digest(part)));
		};

		auto payload = json_value::object({{"gameNumber", json_value::number(game)},
			{"side", json_value::string(seat == side::left ? "left" : "right")}, {"firstFrame", json_value::number(first_frame)},
			{"frameCount", json_value::number(frames.size())}, {"encoding", json_value::string("pbd-pad-v1")}});
		auto both = json_value::object({{"encoding", json_value::string("pbd-paired-pad-v1")}});
		auto applied = json_value::object({{"encoding", json_value::string("pbd-applied-pad-v1")}});
		auto facts = json_value::object({{"encoding", json_value::string(sync_encoding)}, {"definition", json_value::string(sync_definition)}});
		append(payload, local);
		append(both, paired);
		append(applied, played);
		append(facts, sync);
		payload.fields.emplace_back("pairedData", std::move(both));
		payload.fields.emplace_back("appliedData", std::move(applied));
		payload.fields.emplace_back("syncFacts", std::move(facts));
		return payload;
	}
} // namespace pbd::lobby_set
