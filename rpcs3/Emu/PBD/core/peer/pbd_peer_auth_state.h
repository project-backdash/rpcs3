#pragma once

#include "Emu/PBD/core/peer/pbd_peer_auth.h"

#include <mutex>
#include <vector>

namespace pbd::peer_auth
{
	struct received
	{
		std::span<const std::uint8_t> payload;
		std::uint64_t epoch;
	};

	// The socket receiver and the owning boundary share one key epoch. Queued bytes from a retired epoch stay unusable.
	class state
	{
		mutable std::mutex m_mutex;
		std::vector<key> m_fingerprints;
		std::optional<key> m_send_key, m_receive_key;
		bool m_required = false;
		sequence_window m_received;
		std::uint64_t m_sent = 0, m_epoch = 0;

	public:
		~state();
		bool install(const key& secret, std::uint32_t local_role);
		bool can_learn() const;
		bool retired() const;
		void retire();
		bool current(std::uint64_t epoch) const;
		std::uint64_t epoch() const;
		// The returned payload borrows bytes even after the state lock is released. Consume it before reusing that buffer.
		std::optional<received> receive(std::span<const std::uint8_t> bytes, pbd::peer_diagnostics::rejection* rejected = nullptr);
		std::size_t send(std::span<const std::uint8_t> payload, std::span<std::uint8_t> output);
	};
} // namespace pbd::peer_auth
