#include "Emu/PBD/core/peer/pbd_peer_auth.h"

#include "Crypto/utils.h"
#include "Crypto/sha256.h"

#include <algorithm>

namespace pbd::peer_auth
{
	namespace
	{
		constexpr std::array<std::uint8_t, 8> magic{'P', 'B', 'D', '-', 'A', 'U', 'T', 'H'};
		constexpr std::uint32_t version = 1;
	} // namespace

	std::optional<key> hmac_sha256(std::span<const std::uint8_t> secret, std::span<const std::uint8_t> message)
	{
		if (secret.size() > 64)
			return {};
		std::array<std::uint8_t, 64> inner_pad{}, outer_pad{};
		for (std::size_t i = 0; i < inner_pad.size(); ++i)
		{
			const auto byte = i < secret.size() ? secret[i] : 0;
			inner_pad[i] = static_cast<std::uint8_t>(byte ^ 0x36);
			outer_pad[i] = static_cast<std::uint8_t>(byte ^ 0x5c);
		}
		mbedtls_sha256_context context;
		mbedtls_sha256_init(&context);
		std::array<std::uint8_t, 32> digest{};
		const bool ok = mbedtls_sha256_starts_ret(&context, 0) == 0 &&
		                mbedtls_sha256_update_ret(&context, inner_pad.data(), inner_pad.size()) == 0 &&
		                mbedtls_sha256_update_ret(&context, message.data(), message.size()) == 0 &&
		                mbedtls_sha256_finish_ret(&context, digest.data()) == 0 &&
		                mbedtls_sha256_starts_ret(&context, 0) == 0 &&
		                mbedtls_sha256_update_ret(&context, outer_pad.data(), outer_pad.size()) == 0 &&
		                mbedtls_sha256_update_ret(&context, digest.data(), digest.size()) == 0 &&
		                mbedtls_sha256_finish_ret(&context, digest.data()) == 0;
		mbedtls_sha256_free(&context);
		mbedtls_zeroize(inner_pad.data(), inner_pad.size());
		mbedtls_zeroize(outer_pad.data(), outer_pad.size());
		if (!ok)
		{
			mbedtls_zeroize(digest.data(), digest.size());
			return {};
		}
		std::optional<key> result = digest;
		mbedtls_zeroize(digest.data(), digest.size());
		return result;
	}

	std::optional<tag> authenticate(std::span<const std::uint8_t> secret, std::span<const std::uint8_t> message)
	{
		auto digest = hmac_sha256(secret, message);
		if (!digest)
			return {};
		tag result;
		std::copy_n(digest->begin(), result.size(), result.begin());
		mbedtls_zeroize(digest->data(), digest->size());
		return result;
	}

	std::optional<key> direction_key(const key& secret, std::uint32_t sender_role)
	{
		if (sender_role > 1)
			return {};
		const std::array<std::uint8_t, 12> domain{'P', 'B', 'D', '-', 'T', 'X', '-', '1', static_cast<std::uint8_t>(sender_role), 0, 0, 0};
		return hmac_sha256(secret, domain);
	}

	std::size_t seal(const key& secret, std::uint64_t sequence, std::span<const std::uint8_t> payload,
		std::span<std::uint8_t> output)
	{
		if (!sequence || payload.empty() || payload.size() > maximum_payload_bytes ||
			output.size() < header_bytes + payload.size() + tag{}.size())
			return 0;
		std::copy(magic.begin(), magic.end(), output.begin());
		detail::store(output, 8, version);
		detail::store(output, 12, sequence);
		detail::store(output, 20, static_cast<std::uint32_t>(payload.size()));
		std::copy(payload.begin(), payload.end(), output.begin() + header_bytes);
		const auto authenticated_bytes = header_bytes + payload.size();
		const auto signed_tag = authenticate(secret, output.first(authenticated_bytes));
		if (!signed_tag)
			return 0;
		std::copy(signed_tag->begin(), signed_tag->end(), output.data() + authenticated_bytes);
		return authenticated_bytes + signed_tag->size();
	}

	std::optional<opened> open(const key& secret, std::span<const std::uint8_t> bytes, pbd::peer_diagnostics::rejection* rejected)
	{
		if (rejected)
			*rejected = pbd::peer_diagnostics::rejection::format;
		if (bytes.size() < header_bytes + tag{}.size() || bytes.size() > maximum_bytes ||
			!std::equal(magic.begin(), magic.end(), bytes.begin()) || detail::load<std::uint32_t>(bytes, 8) != version)
			return {};
		const auto sequence = detail::load<std::uint64_t>(bytes, 12);
		const auto size = detail::load<std::uint32_t>(bytes, 20);
		if (!sequence || !size || bytes.size() != header_bytes + size + tag{}.size())
			return {};
		const auto signed_tag = authenticate(secret, bytes.first(header_bytes + size));
		if (rejected)
			*rejected = pbd::peer_diagnostics::rejection::tag;
		if (!signed_tag)
			return {};
		std::uint8_t difference = 0;
		for (std::size_t i = 0; i < signed_tag->size(); ++i)
			difference |= static_cast<std::uint8_t>((*signed_tag)[i] ^ bytes[header_bytes + size + i]);
		if (difference)
			return {};
		if (rejected)
			*rejected = pbd::peer_diagnostics::rejection::none;
		return opened{sequence, bytes.subspan(header_bytes, size)};
	}

	bool sequence_window::accept(std::uint64_t sequence)
	{
		if (!sequence)
			return false;
		if (sequence > m_highest)
		{
			const auto distance = sequence - m_highest;
			m_seen = (distance >= 64 ? 0 : m_seen << distance) | 1;
			m_highest = sequence;
			return true;
		}
		const auto distance = m_highest - sequence;
		if (distance >= 64 || (m_seen & (std::uint64_t{1} << distance)))
			return false;
		m_seen |= std::uint64_t{1} << distance;
		return true;
	}
} // namespace pbd::peer_auth
