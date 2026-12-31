#include "Emu/PBD/core/practice/pbd_practice_streak.h"

#include <cstdio>

namespace pbd::practice::streak
{
	namespace
	{
		constexpr const char* grade_name(grade value) noexcept
		{
			switch (value)
			{
			case grade::perfect: return "PERFECT";
			case grade::great: return "GREAT";
			case grade::good: return "GOOD";
			case grade::fair: return "FAIR";
			default: return "SLOW";
			}
		}

		// A number with at most `decimals` decimals and no trailing zeros ("3.35", "3.4", "3").
		std::string trimmed(double value, int decimals)
		{
			char digits[32]{};
			std::snprintf(digits, sizeof(digits), "%.*f", decimals, value);
			std::string out = digits;
			if (out.find('.') != std::string::npos)
			{
				while (out.back() == '0')
					out.pop_back();
				if (out.back() == '.')
					out.pop_back();
			}
			return out;
		}
	} // namespace

	std::string text(const streak& value)
	{
		if (value.what == kind::single_cancel)
		{
			// "BACKDASH CANCEL - GREAT" over "1 frame late"; a frame-perfect one needs no detail.
			const auto frames = static_cast<std::uint32_t>(value.cancel_frames);
			const std::uint32_t late = frames > perfect_single_frames ? frames - perfect_single_frames : 0;
			std::string out = std::string("BACKDASH CANCEL - ") + grade_name(grade_of(frames));
			if (late)
				out += "\t" + std::to_string(late) + (late == 1 ? " frame late" : " frames late");
			return out;
		}
		std::string out = std::string(value.what == kind::wavedash ? "WAVEDASH" : "BACKDASH CANCEL") + " x" + std::to_string(value.count) + " - " +
		                  trimmed(value.per_second, 2) + "/s";
		if (value.what == kind::backdash_cancel)
		{
			out += "\tBackdash " + trimmed(value.backdash_frames, 1) + "f";
			if (value.cancels)
				out += ", cancel " + trimmed(value.cancel_frames, 1) + "f (perfect " + std::to_string(perfect_cancel_frames) + "f), " +
				       std::to_string(value.perfect_cancels) + " of " + std::to_string(value.cancels) + " perfect";
		}
		return out;
	}

	std::optional<streak> tracker::frame(std::uint16_t relative) noexcept
	{
		namespace movement = pbd::practice::movement;
		const auto dirs = static_cast<std::uint16_t>(relative & (movement::up | movement::down | movement::forward | movement::back));
		const std::uint32_t now = m_frame++;
		std::optional<streak> ended;
		track_wavedash(relative, dirs, now, ended);
		const auto single = track_backdash(dirs, now, ended);
		m_previous = dirs;
		// A run nothing has extended for link_frames is over.
		for (auto* which : {&m_wave, &m_cancel})
			if (!ended && which->count && now - which->last > link_frames)
				ended = which->finish(which == &m_wave ? kind::wavedash : kind::backdash_cancel);
		// One pop-up a frame: a single cancel that comes with the end of a run shows on the next frame.
		if (single && ended)
			m_waiting = single;
		else if (single)
			ended = single;
		else if (!ended && m_waiting)
		{
			ended = m_waiting;
			m_waiting.reset();
		}
		return ended;
	}

	void tracker::counted(run& which, kind what, std::uint32_t now, std::optional<streak>& ended) noexcept
	{
		if (which.count && now - which.last > link_frames)
			ended = which.finish(what);
		if (!which.count)
			which.first = now;
		++which.count;
		which.last = now;
	}

	void tracker::track_wavedash(std::uint16_t relative, std::uint16_t dirs, std::uint32_t now, std::optional<streak>& ended) noexcept
	{
		namespace movement = pbd::practice::movement;
		// Crouch dash: f, n, (d), d/f. A d/f with a button is an attack out of the crouch dash, not movement.
		const bool f = dirs == movement::forward, n = dirs == 0, d = dirs == movement::down;
		const bool buttons = (relative & ~(movement::up | movement::down | movement::forward | movement::back)) != 0;
		const bool df = dirs == (movement::down | movement::forward);
		if (f)
			m_dash = {1, now};
		else if (n)
		{
			if (m_dash.stage == 1)
				m_dash = {2, now};
			else if (m_dash.stage != 2)
				m_dash = {};
		}
		else if (d)
		{
			if (m_dash.stage >= 2)
				m_dash.stage = 3;
			else
				m_dash = {};
		}
		else
		{
			if (df && !buttons && m_dash.stage >= 2 && now - m_dash.at <= step_frames)
				counted(m_wave, kind::wavedash, now, ended);
			m_dash = {};
		}
	}

	std::optional<streak> tracker::track_backdash(std::uint16_t dirs, std::uint32_t now, std::optional<streak>& ended) noexcept
	{
		namespace movement = pbd::practice::movement;
		// Backdash cancel: b, n, b (the backdash), then d/b while it runs (the cancel). Leaving d/b gives the next b.
		const bool n = dirs == 0;
		const bool b = dirs == movement::back, db = dirs == (movement::down | movement::back);
		if (b && m_previous != movement::back)
		{
			m_backdash_at = m_released && now - m_released_at <= step_frames ? std::optional<std::uint32_t>(now) : std::nullopt;
			m_released = false;
			// The held back of a backdash that a cancel led into: that cancel took from its d/b to here.
			if (m_backdash_at && m_cancel_at && m_cancel.count && now - *m_cancel_at <= link_frames)
				m_cancel.add_cancel(now - *m_cancel_at);
			if (m_backdash_at)
				m_cancel_at.reset();
		}
		else if (n && (m_previous == movement::back || m_previous == (movement::down | movement::back)))
		{
			m_released = true;
			m_released_at = now;
		}
		else if (!n && !b && !db)
			m_released = false;
		// Forward or up ends the backdash, so a later d/b does not cancel it, and a cancel already made leads into nothing.
		if (dirs & (movement::forward | movement::up))
		{
			m_backdash_at.reset();
			m_cancel_at.reset();
		}
		// A single cancel ends on the first b after its d/b, held or released to neutral first; anything else drops it.
		std::optional<streak> single;
		if (m_single_at)
		{
			if (b && m_previous != movement::back)
			{
				if (now - *m_single_at <= step_frames)
				{
					single = streak{kind::single_cancel, 1};
					single->cancel_frames = static_cast<double>(now - *m_single_at);
				}
				m_single_at.reset();
			}
			else if (!db && !n)
				m_single_at.reset();
		}
		if (db && m_backdash_at && now - *m_backdash_at <= step_frames)
		{
			counted(m_cancel, kind::backdash_cancel, now, ended);
			m_cancel.held += now - *m_backdash_at;
			m_cancel_at = now;
			m_single_at = now;
			m_backdash_at.reset();
		}
		return single;
	}
} // namespace pbd::practice::streak
