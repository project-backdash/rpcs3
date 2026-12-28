#pragma once

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace pbd::peer_auth
{
	using key = std::array<std::uint8_t, 32>;
	using tag = std::array<std::uint8_t, 16>;
	inline constexpr std::size_t header_bytes = 24, maximum_payload_bytes = 512;
	inline constexpr std::size_t maximum_bytes = header_bytes + maximum_payload_bytes + tag{}.size();

	// HMAC-SHA-256 (RFC 2104) for secrets of one block at most. Written out here because the SHA-256 of rpcs3/Crypto comes
	// without an HMAC. rpcs3/tests/pbd/peer_auth_test.cpp compares it with vectors of RFC 4231.
	std::optional<key> hmac_sha256(std::span<const std::uint8_t> secret, std::span<const std::uint8_t> message);

	// A packet's tag: the first half of the HMAC.
	std::optional<tag> authenticate(std::span<const std::uint8_t> secret, std::span<const std::uint8_t> message);

	// Opposite directions use different keys: reflecting an authentic outbound packet cannot consume an inbound sequence.
	std::optional<key> direction_key(const key& secret, std::uint32_t sender_role);

	namespace detail
	{
		using pbd::bytes::load;
		using pbd::bytes::store;
	} // namespace detail

	// The sequence and the complete inner codec bytes are authenticated before a receiver interprets any game field.
	std::size_t seal(const key& secret, std::uint64_t sequence, std::span<const std::uint8_t> payload,
		std::span<std::uint8_t> output);

	struct opened
	{
		std::uint64_t sequence;
		std::span<const std::uint8_t> payload;
	};

	std::optional<opened> open(const key& secret, std::span<const std::uint8_t> bytes, pbd::peer_diagnostics::rejection* rejected = nullptr);

	// Reordered UDP packets within one input window remain usable; a replay never changes endpoint or peer state.
	class sequence_window
	{
		std::uint64_t m_highest = 0, m_seen = 0;

	public:
		bool accept(std::uint64_t sequence);
	};
} // namespace pbd::peer_auth
