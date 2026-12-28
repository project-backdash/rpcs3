#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"

#include "Crypto/utils.h"
#include "Crypto/sha256.h"

#include <algorithm>
#include <limits>
#include <new>

namespace pbd::peer_auth
{
	state::~state()
	{
		if (m_send_key)
			mbedtls_zeroize(m_send_key->data(), m_send_key->size());
		if (m_receive_key)
			mbedtls_zeroize(m_receive_key->data(), m_receive_key->size());
	}

	bool state::install(const key& secret, std::uint32_t local_role)
	{
		std::lock_guard lock(m_mutex);
		key fingerprint{};
		if (mbedtls_sha256_ret(secret.data(), secret.size(), fingerprint.data(), 0) != 0 ||
			std::find(m_fingerprints.begin(), m_fingerprints.end(), fingerprint) != m_fingerprints.end() ||
			m_epoch == std::numeric_limits<std::uint64_t>::max())
			return false;
		auto send_key = direction_key(secret, local_role), receive_key = direction_key(secret, 1 - local_role);
		if (!send_key || !receive_key)
		{
			if (send_key)
				mbedtls_zeroize(send_key->data(), send_key->size());
			if (receive_key)
				mbedtls_zeroize(receive_key->data(), receive_key->size());
			return false;
		}
		try
		{
			m_fingerprints.push_back(fingerprint);
		}
		catch (const std::bad_alloc&)
		{
			mbedtls_zeroize(send_key->data(), send_key->size());
			mbedtls_zeroize(receive_key->data(), receive_key->size());
			return false;
		}
		if (m_send_key)
			mbedtls_zeroize(m_send_key->data(), m_send_key->size());
		if (m_receive_key)
			mbedtls_zeroize(m_receive_key->data(), m_receive_key->size());
		m_required = true;
		m_send_key = *send_key;
		m_receive_key = *receive_key;
		mbedtls_zeroize(send_key->data(), send_key->size());
		mbedtls_zeroize(receive_key->data(), receive_key->size());
		m_sent = 0;
		m_received = {};
		++m_epoch;
		return true;
	}

	bool state::can_learn() const
	{
		std::lock_guard lock(m_mutex);
		return m_receive_key.has_value();
	}

	bool state::retired() const
	{
		std::lock_guard lock(m_mutex);
		return m_required && !m_receive_key;
	}

	void state::retire()
	{
		std::lock_guard lock(m_mutex);
		if (!m_required || !m_receive_key)
			return;
		mbedtls_zeroize(m_send_key->data(), m_send_key->size());
		mbedtls_zeroize(m_receive_key->data(), m_receive_key->size());
		m_send_key.reset();
		m_receive_key.reset();
		if (m_epoch != std::numeric_limits<std::uint64_t>::max())
			++m_epoch;
	}

	bool state::current(std::uint64_t epoch) const
	{
		std::lock_guard lock(m_mutex);
		return m_epoch == epoch && (!m_required || m_receive_key.has_value());
	}

	std::uint64_t state::epoch() const
	{
		std::lock_guard lock(m_mutex);
		return m_epoch;
	}

	std::optional<received> state::receive(std::span<const std::uint8_t> bytes, pbd::peer_diagnostics::rejection* rejected)
	{
		const auto refuse = [&](pbd::peer_diagnostics::rejection reason) -> std::optional<received>
		{
			if (rejected)
				*rejected = reason;
			return {};
		};
		if (rejected)
			*rejected = pbd::peer_diagnostics::rejection::none;
		key secret{};
		std::uint64_t epoch = 0;
		{
			std::lock_guard lock(m_mutex);
			if (!m_receive_key)
			{
				if (m_required)
					return refuse(pbd::peer_diagnostics::rejection::epoch);
				return received{bytes, m_epoch};
			}
			secret = *m_receive_key;
			epoch = m_epoch;
		}
		// Anyone can send to the open port, and the game thread needs the lock to send, so no signature is checked under it.
		const auto message = open(secret, bytes, rejected);
		mbedtls_zeroize(secret.data(), secret.size());
		if (!message)
			return {};
		std::lock_guard lock(m_mutex);
		if (!m_receive_key || m_epoch != epoch)
			return refuse(pbd::peer_diagnostics::rejection::epoch);
		if (!m_received.accept(message->sequence))
			return refuse(pbd::peer_diagnostics::rejection::replay);
		return received{message->payload, epoch};
	}

	std::size_t state::send(std::span<const std::uint8_t> payload, std::span<std::uint8_t> output)
	{
		std::lock_guard lock(m_mutex);
		if (!m_send_key)
		{
			if (m_required)
				return 0;
			if (payload.size() > output.size())
				return 0;
			std::copy(payload.begin(), payload.end(), output.begin());
			return payload.size();
		}
		if (m_sent == std::numeric_limits<std::uint64_t>::max())
			return 0;
		const auto size = seal(*m_send_key, m_sent + 1, payload, output);
		if (size)
			++m_sent;
		return size;
	}
} // namespace pbd::peer_auth
