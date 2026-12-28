#pragma once

// Reads P1's wavedash and backdash-cancel patterns; runs of min_streak or more report pace and timing.

#include <cstdint>
#include <optional>
#include <string>

#include "Emu/PBD/core/practice/pbd_movement_observation.h"

namespace pbd::practice::streak
{
	enum class kind : std::uint8_t
	{
		wavedash,
		backdash_cancel,
		// One backdash cancel, as soon as it is done.
		single_cancel
	};

	struct streak
	{
		kind what = kind::wavedash;
		// A single cancel: 1, with cancel_frames its frames from the d/b to the b after it.
		std::uint32_t count = 0;
		// Moves a second over the run, from the first move to the last.
		double per_second = 0.0;
		// Backdash cancel averages: back held before the cancel and the cancel-to-backdash time.
		double backdash_frames = 0.0, cancel_frames = 0.0;
		std::uint32_t cancels = 0, perfect_cancels = 0;
	};

	// The fastest cancel: one frame each of d/b, b and neutral, so the next backdash's held back is the fourth frame.
	inline constexpr std::uint32_t perfect_cancel_frames = 3;

	// A single cancel's grade from its d/b to the next b; later than step_frames is not a cancel.
	enum class grade : std::uint8_t
	{
		perfect,
		great,
		good,
		fair,
		slow
	};
	inline constexpr std::uint32_t perfect_single_frames = 1;
	inline constexpr grade grade_of(std::uint32_t frames) noexcept
	{
		const std::uint32_t late = frames > perfect_single_frames ? frames - perfect_single_frames : 0;
		return late >= 4 ? grade::slow : static_cast<grade>(late);
	}

	// A run is min_streak quick moves, each within link_frames of the one before.
	inline constexpr std::uint32_t min_streak = 3, link_frames = 40, step_frames = 16;
	// How long the pop-up stays, about as long as the game shows a combo's damage.
	inline constexpr std::uint32_t shown_frames = 120;

	// The pop-up's text: "WAVEDASH x31 - 3.35/s", the pace with two decimals at most. A backdash cancel run adds a detail
	// line after a tab (the toast's title/detail split): "Backdash 9.2f, cancel 3.6f (perfect 3f), 7 of 11 perfect".
	std::string text(const streak& value);

	class tracker
	{
	public:
		// One frame of P1's input, opponent-relative (pbd::practice::movement::oriented with P1's side). Returns the run that
		// ended on this frame, when it was long enough to show.
		std::optional<streak> frame(std::uint16_t relative) noexcept;

		void reset() noexcept
		{
			*this = {};
		}

	private:
		struct run
		{
			std::uint32_t count = 0, first = 0, last = 0;
			// Backdash cancels: the frames each backdash's back was held, and each timed cancel.
			std::uint32_t held = 0, cancel_total = 0, cancels = 0, perfect = 0;
			void add_cancel(std::uint32_t frames) noexcept
			{
				cancel_total += frames;
				++cancels;
				if (frames <= perfect_cancel_frames)
					++perfect;
			}
			// The run as shown when it was long enough; either way it starts again.
			std::optional<streak> finish(kind what) noexcept
			{
				std::optional<streak> out;
				if (count >= min_streak && last > first)
				{
					out = streak{what, count, static_cast<double>(count - 1) * 60.0 / static_cast<double>(last - first)};
					out->backdash_frames = static_cast<double>(held) / count;
					out->cancels = cancels;
					out->perfect_cancels = perfect;
					if (cancels)
						out->cancel_frames = static_cast<double>(cancel_total) / cancels;
				}
				*this = {};
				return out;
			}
		};
		static void counted(run& which, kind what, std::uint32_t now, std::optional<streak>& ended) noexcept;

		void track_wavedash(std::uint16_t relative, std::uint16_t dirs, std::uint32_t now, std::optional<streak>& ended) noexcept;

		std::optional<streak> track_backdash(std::uint16_t dirs, std::uint32_t now, std::optional<streak>& ended) noexcept;

		struct dash_step
		{
			std::uint32_t stage = 0; // 1: f, 2: n after it, 3: d after that
			std::uint32_t at = 0;    // the frame the n came (stage 2 on), or the f
		};
		std::uint32_t m_frame = 0;
		dash_step m_dash;
		run m_wave, m_cancel;
		std::uint16_t m_previous = 0;
		bool m_released = false;
		std::uint32_t m_released_at = 0;
		std::optional<std::uint32_t> m_backdash_at;
		// The frame of the last counted d/b cancel, until the next backdash's held back measures it.
		std::optional<std::uint32_t> m_cancel_at;
		// The same d/b, until the b after it completes the single cancel; and a single cancel held back for a frame.
		std::optional<std::uint32_t> m_single_at;
		std::optional<streak> m_waiting;
	};
} // namespace pbd::practice::streak
