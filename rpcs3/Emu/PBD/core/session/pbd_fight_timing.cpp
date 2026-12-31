#include "Emu/PBD/core/session/pbd_fight_timing.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <new>
#include <utility>

namespace pbd::fight_timing
{
	bool requested() noexcept
	{
		return pbd::configuration::current().launch().fight_timing;
	}

	// At a session's first boundary, so no fight frame allocates; pages are touched only as frames arrive. Without the
	// memory the session plays on and its games have no timing.
	void counter::prepare() noexcept
	{
		try
		{
			m_frames.reserve(maximum_frames);
			m_clocks.reserve(reserved_spans);
		}
		catch (const std::bad_alloc&)
		{
		}
	}

	void counter::forward(std::uint64_t epoch, std::uint32_t boundary, bool fighting)
	{
		std::lock_guard lock(m_mutex);
		if (epoch != m_epoch)
		{
			m_frames.clear();
			m_clocks.clear();
			m_gaps = {};
			m_epoch = epoch;
			m_span = m_ordinal = 0;
			m_fighting = m_overflow = false;
			prepare();
		}
		m_current_boundary = boundary;
		if (!fighting)
		{
			m_fighting = false;
			return;
		}
		if (!m_fighting)
		{
			++m_span;
			m_ordinal = 0;
			m_fighting = true;
		}
	}

	void counter::produced(std::uint64_t epoch, std::uint32_t boundary)
	{
		std::lock_guard lock(m_mutex);
		if (epoch != m_epoch || boundary != m_current_boundary || !m_fighting)
			return;
		const auto place = frame_at(boundary);
		if (place != m_frames.end() && place->boundary == boundary)
			return;
		if (m_frames.size() >= maximum_frames || m_frames.size() == m_frames.capacity())
		{
			m_overflow = true;
			return;
		}
		m_frames.insert(place, frame{m_span, m_ordinal++, boundary});
	}

	void counter::unlabelled(std::uint64_t epoch, std::uint32_t boundary)
	{
		std::lock_guard lock(m_mutex);
		if (epoch == m_epoch && boundary == m_current_boundary && m_fighting)
			m_overflow = true;
	}

	void counter::delivered(std::uint64_t epoch, std::uint32_t boundary, std::uint64_t now_ns, bool live, bool proved, bool visible)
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
			if (m_clocks.size() == m_clocks.capacity())
				m_overflow = true;
			else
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

	std::optional<result> counter::take(std::uint64_t epoch, std::uint32_t first, std::uint32_t end)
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
		m_gaps.incomplete = m_overflow;
		m_overflow = false;
		m_last_gaps = std::exchange(m_gaps, {});
		return available && delivered && counts.fight_frames ? std::optional{counts} : std::nullopt;
	}

	gaps counter::last_gaps()
	{
		std::lock_guard lock(m_mutex);
		return m_last_gaps;
	}
} // namespace pbd::fight_timing
