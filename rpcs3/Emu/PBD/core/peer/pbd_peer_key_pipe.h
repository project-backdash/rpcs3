#pragma once

#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <chrono>
#include <string>
#include <string_view>

namespace pbd::peer_key_pipe
{
	inline constexpr std::array<std::uint8_t, 8> magic{'P', 'B', 'D', 'K', 'E', 'Y', '0', '1'};
	using nonce = std::array<std::uint8_t, 32>;
	using request_bytes = std::array<std::uint8_t, 120>;
	using response_bytes = std::array<std::uint8_t, 48>;
	using ack_bytes = std::array<std::uint8_t, 16>;

	inline std::optional<request_bytes> request(std::uint32_t role, std::uint32_t transport_tag,
		std::string_view set_id, const nonce& child_nonce)
	{
		if (role > 1 || set_id.empty() || set_id.size() > 64 ||
			std::any_of(set_id.begin(), set_id.end(), [](unsigned char c)
				{
					return c < 0x21 || c > 0x7e;
				}))
			return {};
		request_bytes result{};
		std::copy(magic.begin(), magic.end(), result.begin());
		peer_auth::detail::store(std::span(result), 8, std::uint32_t{1});
		peer_auth::detail::store(std::span(result), 12, role);
		peer_auth::detail::store(std::span(result), 16, transport_tag);
		peer_auth::detail::store(std::span(result), 20, static_cast<std::uint32_t>(set_id.size()));
		std::copy(child_nonce.begin(), child_nonce.end(), result.begin() + 24);
		std::copy(set_id.begin(), set_id.end(), result.begin() + 56);
		return result;
	}

	inline std::optional<peer_auth::key> read_response(std::span<const std::uint8_t> bytes)
	{
		if (bytes.size() != response_bytes{}.size() || !std::equal(magic.begin(), magic.end(), bytes.begin()) ||
			peer_auth::detail::load<std::uint32_t>(bytes, 8) != 1 || peer_auth::detail::load<std::uint32_t>(bytes, 12) != 1)
			return {};
		peer_auth::key result;
		std::copy_n(bytes.begin() + 16, result.size(), result.begin());
		return result;
	}

	inline bool complete_install(peer_auth::state& state, bool acknowledged)
	{
		if (!acknowledged)
			state.retire();
		return acknowledged;
	}

	struct descriptor
	{
		std::filesystem::path::string_type path;
		nonce child_nonce;
		std::string initial_set_id;
	};
	// Unavailable hosts refuse key delivery; no key is read from another source.
	bool available() noexcept;
	std::optional<descriptor> inherited_descriptor();
	bool install(peer_auth::state& state, const descriptor& pipe, std::uint32_t role,
		std::uint32_t transport_tag, std::string_view set_id);

} // namespace pbd::peer_key_pipe
