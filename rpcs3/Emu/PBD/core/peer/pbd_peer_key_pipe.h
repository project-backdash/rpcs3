#pragma once

#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"
#include "Crypto/utils.h"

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

	// The set a key belongs to: 1 to 64 printable ASCII characters, none of them a space.
	template <typename Char>
	bool valid_set_id(std::basic_string_view<Char> id)
	{
		if (id.empty() || id.size() > 64)
			return false;
		for (const Char c : id)
			if (c < 0x21 || c > 0x7e)
				return false;
		return true;
	}

	inline std::optional<request_bytes> request(std::uint32_t role, std::uint32_t transport_tag,
		std::string_view set_id, const nonce& child_nonce)
	{
		if (role > 1 || !valid_set_id(set_id))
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

	// The exchange over whatever carries it: the request, the launcher's response and, once the key is installed, the
	// acknowledgement. transfer(bytes, writing) moves every byte or fails. The key is consumed directly into the epoch state;
	// no caller or file receives its printable representation.
	template <typename Transfer>
	bool exchange(peer_auth::state& state, request_bytes& bytes, std::uint32_t role, Transfer transfer)
	{
		if (!transfer(std::span<std::uint8_t>(bytes), true))
			return false;
		response_bytes response{};
		const bool complete = transfer(std::span<std::uint8_t>(response), false);
		auto secret = complete ? read_response(response) : std::nullopt;
		mbedtls_zeroize(response.data(), response.size());
		if (!secret)
			return false;
		const bool installed = state.install(*secret, role);
		mbedtls_zeroize(secret->data(), secret->size());
		if (!installed)
			return false;
		ack_bytes ack{};
		std::copy(magic.begin(), magic.end(), ack.begin());
		peer_auth::detail::store(std::span(ack), 8, std::uint32_t{1});
		peer_auth::detail::store(std::span(ack), 12, std::uint32_t{2});
		return complete_install(state, transfer(std::span<std::uint8_t>(ack), true));
	}

	struct descriptor
	{
		std::filesystem::path::string_type path;
		nonce child_nonce;
		std::string initial_set_id;
	};
	using native_view = std::basic_string_view<pbd::env::native_char>;
	// The launcher names the pipe pbd-peer-key-<UUID>, with what each platform puts before and after it
	// (pbd_peer_key_pipe.cpp).
	inline bool names_key_pipe(native_view name)
	{
		constexpr std::string_view prefix = "pbd-peer-key-";
		return name.size() == prefix.size() + 36 && std::equal(prefix.begin(), prefix.end(), name.begin());
	}
	// What the launcher states for the pipe at `path`: the nonce in lowercase hex and the set of the first key.
	inline std::optional<descriptor> read_descriptor(native_view path, native_view hex, native_view set_id)
	{
		descriptor result{std::filesystem::path::string_type(path), {}, {}};
		if (!valid_set_id(set_id) || !pbd::json::parse_lower_hex(hex, result.child_nonce))
			return {};
		for (const auto c : set_id)
			result.initial_set_id += static_cast<char>(c);
		return result;
	}
	// Unavailable hosts refuse key delivery; no key is read from another source.
	bool available() noexcept;
	std::optional<descriptor> inherited_descriptor();
	bool install(peer_auth::state& state, const descriptor& pipe, std::uint32_t role,
		std::uint32_t transport_tag, std::string_view set_id);

} // namespace pbd::peer_key_pipe
