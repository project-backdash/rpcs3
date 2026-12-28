#pragma once

// One file of the players' confirmed input (spectator-input-N.bin): a header that names the set, the game and the place
// of its frames, then the frames. docs/design/spectator-wire.md has the layout.

#include "Emu/PBD/core/match/pbd_spectator_manifest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace pbd::spectator
{
	inline constexpr std::size_t header_bytes = 96, frame_bytes = 64, packet_frames = 120;
	inline constexpr std::size_t applied_frame_bytes = 80;
	inline constexpr std::size_t maximum_packet_bytes = header_bytes + packet_frames * applied_frame_bytes;

	// The most frames one game can have.
	inline constexpr u32 maximum_frames = 65536;

	// The host's SHA-256.
	using packet_hash = digest (*)(const std::uint8_t* bytes, std::size_t size);

	// What both players pressed at one input boundary, and what the players' game looked like there.
	struct frame
	{
		std::array<std::uint16_t, 2> pads{};
		std::array<u32, 2> look_slots{};
		u32 boundary = 0, segment = 0, counter = 0, scene = 0, mask = 0, gate_hold = 0;
		std::array<u64, 3> combat{};
		std::array<std::uint16_t, 2> applied{};
		bool applied_verified = false;
	};

	struct packet_header
	{
		u64 generation = 0;
		u32 game = 0, first = 0, count = 0, serial = 0;
		// Whether every frame also holds the words that the players' games used.
		bool applied = false;
		// Whether the bits without a meaning are zero.
		bool canonical = false;
		digest binding{}, payload{};
		std::size_t row_bytes() const
		{
			return applied ? applied_frame_bytes : frame_bytes;
		}
	};
	// The header of `packet`, or nothing when the file is no input packet.
	std::optional<packet_header> read_packet_header(std::span<const std::uint8_t> packet);
	// Whether the header has a number of frames that a packet can hold, and a packet of `size` bytes holds exactly those.
	bool complete(const packet_header& header, std::size_t size);
	// Reads the frames of a complete packet into `out`. `costumes` when the pads name custom costume slots; no frame lies
	// before `origin`, the game's first boundary. Returns the refusal, or null.
	const char* read_packet_frames(std::span<const std::uint8_t> packet, const packet_header& header, bool costumes, u32 origin,
		std::vector<frame>& out);
	// The sync record of the packet's first frame.
	std::span<const std::uint8_t, pbd::lobby_set::sync_record_bytes> first_sync_record(std::span<const std::uint8_t> packet);
} // namespace pbd::spectator
