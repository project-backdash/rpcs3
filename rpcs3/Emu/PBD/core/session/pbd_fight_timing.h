#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>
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
		bool incomplete = false; // a lost label or insufficient space for frames or clocks
	};

	bool requested() noexcept;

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
		// A span is one fight phase and a game's result closes its spans, so a set keeps far fewer open; exhaustion
		// costs the game its timing, never an allocation on delivery.
		static constexpr std::size_t reserved_spans = 64;
		std::mutex m_mutex;
		std::vector<frame> m_frames;
		std::vector<clock> m_clocks;
		std::uint64_t m_epoch = 0, m_span = 0, m_ordinal = 0;
		gaps m_gaps, m_last_gaps;
		std::uint32_t m_current_boundary = ~std::uint32_t{0};
		bool m_fighting = false, m_overflow = false;

		void prepare() noexcept;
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

		void forward(std::uint64_t epoch, std::uint32_t boundary, bool fighting);
		void produced(std::uint64_t epoch, std::uint32_t boundary);
		// A rendered fight frame whose label was lost: its delivery can never be seen, so the game has no timing.
		void unlabelled(std::uint64_t epoch, std::uint32_t boundary);
		void delivered(std::uint64_t epoch, std::uint32_t boundary, std::uint64_t now_ns, bool live, bool proved, bool visible);
		std::optional<result> take(std::uint64_t epoch, std::uint32_t first, std::uint32_t end);
		/** The gaps counted up to the last take(): what kept a game without timing. */
		gaps last_gaps();
	};
	inline counter samples;
} // namespace pbd::fight_timing
