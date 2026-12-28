#include "Emu/PBD/core/match/pbd_spectator_packet.h"

#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/util/pbd_bytes.h"

#include <algorithm>

namespace pbd::spectator
{
	namespace
	{
		constexpr std::array<std::uint8_t, 8> magic{'P', 'B', 'D', 'S', 'P', 'C', '1', 0};
		// A row holds two pads of 8 bytes, the sync record and, in a packet with applied words, two more pads.
		constexpr std::size_t pad_bytes = 8, facts_at = 2 * pad_bytes, applied_at = facts_at + pbd::lobby_set::sync_record_bytes;

		bool all_zero(std::span<const std::uint8_t> bytes)
		{
			return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t byte)
				{
					return byte == 0;
				});
		}

		// Whether the players' game can have looked like this at a frame after `previous`.
		bool can_follow(const pbd::lobby_set::sync_facts& facts, u32 origin, const frame* previous)
		{
			return facts.boundary >= origin && facts.boundary <= maximum_boundary && (!previous || facts.boundary > previous->boundary) &&
			       possible_outside(facts);
		}
	} // namespace

	std::optional<packet_header> read_packet_header(std::span<const std::uint8_t> packet)
	{
		using pbd::bytes::load;
		if (packet.size() < header_bytes || packet.size() > maximum_packet_bytes || !std::equal(magic.begin(), magic.end(), packet.begin()))
			return {};
		packet_header out;
		out.generation = load<u64>(packet, 8);
		out.game = load<u32>(packet, 16);
		out.first = load<u32>(packet, 20);
		out.count = load<std::uint16_t>(packet, 24);
		const auto flags = load<std::uint16_t>(packet, 26);
		out.applied = (flags & 1u) != 0;
		out.canonical = flags <= 1;
		out.serial = load<u32>(packet, 28);
		std::copy_n(packet.begin() + 32, out.binding.size(), out.binding.begin());
		std::copy_n(packet.begin() + 64, out.payload.size(), out.payload.begin());
		return out;
	}

	bool complete(const packet_header& header, std::size_t size)
	{
		return header.canonical && header.count && header.count <= packet_frames && size == header_bytes + header.count * header.row_bytes();
	}

	const char* read_packet_frames(std::span<const std::uint8_t> packet, const packet_header& header, bool costumes, u32 origin,
		std::vector<frame>& out)
	{
		for (u32 i = 0; i < header.count; ++i)
		{
			const auto row = packet.subspan(header_bytes + i * header.row_bytes(), header.row_bytes());
			frame item;
			for (u32 port = 0; port < 2; ++port)
			{
				const auto pad = row.subspan(port * pad_bytes, pad_bytes);
				item.pads[port] = pbd::bytes::load<std::uint16_t>(pad, 0);
				// The third byte of a set whose players pick in the game is the costume slot. Every other spare byte is zero.
				const u32 slot = pad[2];
				item.look_slots[port] = costumes && slot <= pbd::peer_message::max_look_slot ? slot : 0;
				if (!all_zero(pad.subspan(costumes ? 3u : 2u)))
					return "noncanonical_pad";
			}
			const auto facts = pbd::lobby_set::read_sync_record(row.subspan<facts_at, pbd::lobby_set::sync_record_bytes>());
			item.boundary = facts.boundary;
			item.segment = facts.segment;
			item.counter = facts.counter;
			item.scene = facts.scene;
			item.mask = facts.mask;
			item.gate_hold = facts.gate_hold;
			item.combat = facts.combat;
			item.applied_verified = header.applied;
			for (u32 port = 0; header.applied && port < 2; ++port)
			{
				const auto pad = row.subspan(applied_at + port * pad_bytes, pad_bytes);
				item.applied[port] = pbd::bytes::load<std::uint16_t>(pad, 0);
				if (!all_zero(pad.subspan(2)))
					return "noncanonical_applied_pad";
			}
			if (!can_follow(facts, origin, out.empty() ? nullptr : &out.back()))
				return "sync_facts_invalid";
			out.push_back(item);
		}
		return nullptr;
	}

	std::span<const std::uint8_t, pbd::lobby_set::sync_record_bytes> first_sync_record(std::span<const std::uint8_t> packet)
	{
		return packet.subspan<header_bytes + facts_at, pbd::lobby_set::sync_record_bytes>();
	}
} // namespace pbd::spectator
