#pragma once

#include "Emu/PBD/core/display/pbd_live_stats_state.h"

namespace pbd::live_stats
{
	constexpr std::uint32_t sat32(std::uint64_t value) noexcept
	{
		return value > 0xffffffffull ? 0xffffffffu : static_cast<std::uint32_t>(value);
	}

	// Completed live fight frames per wall-clock interval. Peer waits and rendering can both reduce game pace.
	class fight_pace
	{
		std::uint32_t first = 0, previous = 0;
		std::uint64_t started = 0, last = 0;
		bool seen = false, slow = false;

	public:
		bool observe(std::uint32_t frame, std::uint64_t now_us, bool fighting) noexcept;
	};

	// Mean of the newest min(n, 32) round trips in O(1). 32 is the window the session already uses for its one-way estimate.
	struct rtt_window
	{
		static constexpr std::uint32_t size = 32;
		std::array<std::uint32_t, size> ring{};
		std::uint64_t count = 0, sum = 0;
		constexpr void add(std::uint32_t value) noexcept
		{
			auto& slot = ring[count % size];
			if (count >= size)
				sum -= slot;
			slot = value;
			sum += value;
			count++;
		}
		constexpr std::uint32_t mean() const noexcept
		{
			const std::uint64_t n = std::min<std::uint64_t>(count, size);
			return n ? static_cast<std::uint32_t>((sum + n / 2) / n) : 0;
		}
	};

	// Interarrival jitter in the integer form of RFC 3550 A.8, over consecutive round trips instead of transit times:
	// J += (|R_k - R_(k-1)| - J) / 16, state scaled by 16. The first sample only sets R_(k-1).
	struct jitter_filter
	{
		std::uint64_t previous = 0, j16 = 0;
		bool has_previous = false;
		constexpr void add(std::uint64_t rtt) noexcept
		{
			if (has_previous)
			{
				const std::uint64_t d = rtt > previous ? rtt - previous : previous - rtt;
				j16 = j16 - ((j16 + 8) >> 4) + d;
			}
			previous = rtt;
			has_previous = true;
		}
		constexpr std::uint32_t value() const noexcept
		{
			return sat32((j16 + 8) >> 4);
		}
	};

	// Owner side. One instance lives in the session's storage; every call is made by the owner PPU (configure() by the configuring
	// thread, before m_active is raised). Only this class writes the block, apart from publish_end below.
	class publisher
	{
	public:
		struct config
		{
			std::uint32_t mode = mode_straight, input_delay = 0;
			bool relayed = false;
		};

		publisher() noexcept : m_block(&stats) {}
		explicit publisher(block& target) noexcept : m_block(&target) {}

		// A new session generation: everything starts clean, then generation + 1 tells the overlay a session is configured.
		void configure(const config& c) noexcept;

		// peer_session::poll, after the round-trip ring write.
		void rtt(std::uint64_t rtt_us) noexcept;

		// The negotiated (or forced) input delay applied at roll_begin - 4 (session: start + 40).
		void peer_delay(std::uint32_t encoded) noexcept
		{
			m_block->peer_delay.store(encoded, r);
		}
		void peer_rollback(std::uint32_t encoded) noexcept
		{
			m_block->peer_rollback.store(encoded, r);
		}
		void next_delay(std::uint32_t encoded) noexcept
		{
			m_block->next_delay.store(encoded, r);
		}
		void input_delay(std::uint32_t delay) noexcept
		{
			m_block->input_delay.store(delay, r);
		}
		// Once a boundary. The recent rollback maximum covers the current and the previous 120-boundary window.
		void boundary() noexcept;

		// The newest boundary is inside a match (the overlay shows only then).
		void match(bool in_match) noexcept
		{
			m_block->in_match.store(in_match ? 1u : 0u, r);
		}

		void pace(std::uint32_t index, std::uint64_t now_us, bool fighting) noexcept
		{
			m_block->game_slow.store(m_pace.observe(index, now_us, fighting) ? 1u : 0u, r);
		}

		// The route the inputs take from now on.
		void relayed(bool value) noexcept
		{
			m_block->relayed.store(value ? 1u : 0u, r);
		}

		// The local player's leave prompt (filter_local_sample): Select held, and the Start + Select hold so far.
		void leave(bool select_held, std::uint32_t hold_ms) noexcept;

		// The other peer's boundary from a received datagram; one that has not arrived by the time 64 newer
		// ones have counts as lost, so a datagram that is only late does not.
		void remote_boundary(std::uint32_t boundary, std::uint32_t first = 0, std::uint32_t aligned = 0) noexcept;

		// An accepted restore.
		void restore(std::uint32_t depth) noexcept;

	private:
		static constexpr auto r = std::memory_order_relaxed;
		block* m_block;
		rtt_window m_rtt{};
		jitter_filter m_jitter{};
		fight_pace m_pace{};
		std::uint32_t m_depth_current = 0, m_depth_previous = 0, m_depth_window_ticks = 0, m_remote_last = 0;
		std::uint64_t m_loss_missed = 0, m_loss_total = 0;
		std::uint64_t m_remote_window = ~std::uint64_t{0}; // Bit n: boundary m_remote_last - n arrived.
		// Positions before the first datagram, and those the sender jumped over at a segment barrier.
		std::uint64_t m_skipped = ~std::uint64_t{1};
		bool m_remote_seen = false;
	};

	// finish() (owner or thread-state thread): the session's end reason, a reason_text literal.
	void publish_end(const char* reason, block& b = stats) noexcept;
} // namespace pbd::live_stats
