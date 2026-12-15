#pragma once

#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace pbd::fight_timing
{
	struct result
	{
		std::uint32_t fight_frames = 0, on_time_frames = 0;
	};

	// Why a game's frames could not be timed: a delivery without proof of its frame, a frame not on the screen, or a
	// delivery older than the one before it.
	struct gaps
	{
		std::uint32_t unproved = 0, hidden = 0, out_of_order = 0;
	};

	inline bool requested() noexcept
	{
		static const bool enabled = []
		{
			const auto* live = pbd::configuration::current().find("PBD_PEER_LIVE");
			return pbd::session_mode::session_requested() && live && std::string_view(live) == "1" &&
			       (pbd::session_mode::lobby_set() || pbd::session_mode::match_standby());
		}();
		return enabled;
	}

	// Frames in a verified fight, kept in boundary order in preallocated lists so the game and render threads never
	// allocate under the lock.
	class counter
	{
		struct frame
		{
			std::uint64_t span = 0, ordinal = 0;
			std::uint32_t boundary = 0;
			bool seen = false, measured = true, on_time = false, unavailable = false;
		};
		struct clock
		{
			std::uint64_t span = 0, at = 0, deadline = 0, ordinal = 0;
		};
		// A span is one fight phase and a game's result closes its spans, so a set keeps far fewer open; more would
		// only grow the list as spans open, never as frames arrive.
		static constexpr std::size_t reserved_spans = 64;
		std::mutex m_mutex;
		std::vector<frame> m_frames;
		std::vector<clock> m_clocks;
		std::uint64_t m_epoch = 0, m_span = 0, m_ordinal = 0;
		gaps m_gaps, m_last_gaps;
		std::uint32_t m_current_boundary = ~std::uint32_t{0};
		bool m_fighting = false, m_overflow = false;

		// The frame of a boundary, or the place that keeps boundary order when it has none.
		std::vector<frame>::iterator frame_at(std::uint32_t boundary)
		{
			return std::ranges::lower_bound(m_frames, boundary, {}, &frame::boundary);
		}
		std::vector<clock>::iterator clock_at(std::uint64_t span)
		{
			return std::ranges::lower_bound(m_clocks, span, {}, &clock::span);
		}

	public:
		static constexpr std::uint64_t period_ns = 1'000'000'000ull / 60;
		// The allowance is shared across successive deadlines, rather than added to every frame's budget.
		static constexpr std::uint64_t timestamp_allowance_ns = 1'000'000;
		static constexpr std::size_t maximum_frames = 216000;

		void forward(std::uint64_t epoch, std::uint32_t boundary, bool fighting)
		{
			std::lock_guard lock(m_mutex);
			if (epoch != m_epoch)
			{
				m_frames.clear();
				m_clocks.clear();
				m_epoch = epoch;
				m_span = m_ordinal = 0;
				m_fighting = m_overflow = false;
			}
			m_current_boundary = boundary;
			if (!fighting)
			{
				m_fighting = false;
				return;
			}
			if (!m_fighting)
			{
				// Set up before the first fight frame, so no frame allocates; pages are touched only as frames arrive.
				if (m_frames.capacity() < maximum_frames)
				{
					m_frames.reserve(maximum_frames);
					m_clocks.reserve(reserved_spans);
				}
				++m_span;
				m_ordinal = 0;
				m_fighting = true;
			}
		}

		void produced(std::uint64_t epoch, std::uint32_t boundary)
		{
			std::lock_guard lock(m_mutex);
			if (epoch != m_epoch || boundary != m_current_boundary || !m_fighting)
				return;
			const auto place = frame_at(boundary);
			if (place != m_frames.end() && place->boundary == boundary)
				return;
			if (m_frames.size() >= maximum_frames)
			{
				m_overflow = true;
				return;
			}
			m_frames.insert(place, frame{m_span, m_ordinal++, boundary});
		}

		void delivered(std::uint64_t epoch, std::uint32_t boundary, std::uint64_t now_ns, bool live, bool proved, bool visible)
		{
			if (!live)
				return;
			std::lock_guard lock(m_mutex);
			const auto found = frame_at(boundary);
			if (epoch != m_epoch || found == m_frames.end() || found->boundary != boundary)
				return;
			auto& value = *found;
			if (!proved || !visible || !now_ns)
			{
				value.unavailable = true;
				(!proved ? m_gaps.unproved : m_gaps.hidden)++;
				return;
			}
			if (value.seen)
				return;
			value.seen = true;
			const auto prior = clock_at(value.span);
			if (prior == m_clocks.end() || prior->span != value.span)
			{
				// One delivered frame anchors each fight span; it supplies no interval measurement itself.
				value.measured = false;
				m_clocks.insert(prior, clock{value.span, now_ns, now_ns, value.ordinal});
				return;
			}
			auto& previous = *prior;
			if (now_ns < previous.at || value.ordinal <= previous.ordinal)
			{
				value.unavailable = true;
				m_gaps.out_of_order++;
				return;
			}
			const auto due = previous.deadline + (value.ordinal - previous.ordinal) * period_ns;
			value.on_time = now_ns <= due + timestamp_allowance_ns;
			previous = {value.span, now_ns, value.on_time ? due : now_ns, value.ordinal};
		}

		std::optional<result> take(std::uint64_t epoch, std::uint32_t first, std::uint32_t end)
		{
			std::lock_guard lock(m_mutex);
			if (epoch != m_epoch || first >= end)
				return {};
			result counts;
			bool available = !m_overflow, delivered = false;
			const auto from = frame_at(first), to = frame_at(end);
			for (auto it = from; it != to; ++it)
			{
				const auto& value = *it;
				available &= !value.unavailable;
				delivered |= value.seen;
				counts.fight_frames += value.measured ? 1u : 0u;
				counts.on_time_frames += value.measured && value.on_time ? 1u : 0u;
				if (const auto open = clock_at(value.span); open != m_clocks.end() && open->span == value.span)
					m_clocks.erase(open);
			}
			m_frames.erase(from, to);
			m_fighting = false;
			m_overflow = false;
			m_last_gaps = std::exchange(m_gaps, {});
			return available && delivered && counts.fight_frames ? std::optional{counts} : std::nullopt;
		}

		/** The gaps counted up to the last take(): what kept a game without timing. */
		gaps last_gaps()
		{
			std::lock_guard lock(m_mutex);
			return m_last_gaps;
		}
	};
	inline counter samples;
} // namespace pbd::fight_timing
