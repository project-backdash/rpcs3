#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <cstdint>

namespace pbd::confirmed_hash
{
	enum class arrival
	{
		immediate,
		deferred
	};
	struct comparison
	{
		std::uint32_t boundary, tick, mask;
		arrival path;
		std::array<std::uint64_t, 3> local, remote;
		bool equal;
	};

	// Stands for the hash of a region whose bytes could not be read. It travels in the hash's place, so the other PC knows.
	inline constexpr std::uint64_t unread_region = ~0ull;

	// Compares the hashes `mask` names and gives the comparison to `record`, whether the peer's hashes came after this side
	// ran the tick (immediate) or before (deferred). Regions that either side could not read take no part: the others can
	// still show a difference, but not that the tick agrees, so it is then one without a report and the result is true.
	template <typename Recorder>
	bool compare_and_record(std::uint32_t boundary, std::uint32_t tick, std::uint32_t mask, arrival path,
		const std::array<std::uint64_t, 3>& local, const std::array<std::uint64_t, 3>& remote, Recorder record)
	{
		std::uint32_t read = 0, differing = 0;
		for (std::uint32_t k = 0; k < 3; ++k)
		{
			if (!((mask >> k) & 1u) || local[k] == unread_region || remote[k] == unread_region)
				continue;
			read |= 1u << k;
			differing |= local[k] != remote[k] ? 1u << k : 0;
		}
		const bool equal = differing == 0;
		if (equal && read != mask)
			return true;
		record(comparison{boundary, tick, read, path, local, remote, equal});
		return equal;
	}
	inline std::optional<std::string> hash_row(const comparison& compared, std::uint32_t deferred_count)
	{
		const bool deferred = compared.path == arrival::deferred;
		if (deferred && compared.equal && deferred_count > 3 && compared.tick % 60 != 0)
			return {};
		std::string out;
		out.reserve(96);
		const auto number = [&](std::uint32_t value)
		{
			std::array<char, 10> digits{};
			const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), value).ptr;
			out.append(digits.data(), end);
		};
		out += "{\"type\":\"hash\",\"boundary\":";
		number(compared.boundary);
		out += ",\"tick\":";
		number(compared.tick);
		out += ",\"equal\":";
		out += compared.equal ? "true" : "false";
		out += deferred ? ",\"deferred\":true}\n" : "}\n";
		return out;
	}

	// A difference ends the set only once a region has differed this many ticks apart, with at least this many reports of it
	// in between. A message carries the newest confirmed tick alone, so on a real connection some ticks have no report.
	inline constexpr std::uint32_t lasting_ticks = 60, lasting_reports = 30;
	// A report this far behind the newest compared tick is not compared any more.
	inline constexpr std::uint32_t late_ticks = 64;

	// The differences of a running scene that may still be there, judged region by region.
	class difference_watch
	{
	public:
		// Notes the regions of `tick` that both sides read and that agree, also when another region was unread.
		void agree(std::uint32_t tick, std::uint32_t mask, const std::array<std::uint64_t, 3>& local, const std::array<std::uint64_t, 3>& remote) noexcept
		{
			for (std::uint32_t k = 0; k < 3; ++k)
				if ((mask >> k) & 1u && local[k] != unread_region && local[k] == remote[k])
					m_agreed[k] = std::max<std::int64_t>(m_agreed[k], tick);
		}
		// Advance only when the report closes the same late ticks in the receiver.
		void checked(std::uint32_t tick) noexcept
		{
			m_newest = std::max(m_newest, tick);
		}

		void differ(const comparison& compared) noexcept
		{
			// Each tick is admitted once. When full the oldest tick is beyond late admission, so any
			// future agreement in a region will supersede its whole older run.
			if (m_count == m_open.size())
			{
				auto& oldest = *std::min_element(m_open.begin(), m_open.end(), [](const auto& a, const auto& b) { return a.tick < b.tick; });
				for (std::uint32_t k = 0; k < 3; ++k)
					if ((standing(oldest) >> k) & 1u)
						m_older[k].add(oldest, m_agreed[k]);
				oldest = compared;
			}
			else
				m_open[m_count++] = compared;
		}
		bool empty() const noexcept
		{
			return !m_count && std::none_of(m_older.begin(), m_older.end(), [](const auto& region) { return region.reports; });
		}
		// A later agreement cancels all older evidence for that region. Only differences that can
		// no longer be split by an arriving agreement count towards the decision.
		template <typename Overtaken>
		std::optional<comparison> lasting(Overtaken overtaken, std::array<std::optional<std::uint32_t>, 3>* candidates = nullptr)
		{
			if (empty())
				return {};
			std::uint32_t kept = 0;
			for (std::uint32_t i = 0; i < m_count; ++i)
			{
				if (!standing(m_open[i]))
					overtaken(m_open[i]);
				else
					m_open[kept++] = m_open[i];
			}
			m_count = kept;
			std::optional<comparison> oldest;
			for (std::uint32_t k = 0; k < 3; ++k)
			{
				auto& prior = m_older[k];
				if (prior.reports && m_agreed[k] >= prior.last)
				{
					overtaken(prior.first);
					prior = {};
				}
				auto region = prior;
				if (candidates && prior.reports)
					(*candidates)[k] = prior.first.tick;
				for (std::uint32_t i = 0; i < m_count; ++i)
				{
					const auto& differing = m_open[i];
					if (!((standing(differing) >> k) & 1u))
						continue;
					if (candidates && (!(*candidates)[k] || differing.tick < *(*candidates)[k]))
						(*candidates)[k] = differing.tick;
					if (m_newest - differing.tick >= late_ticks)
						region.add(differing, m_agreed[k]);
				}
				if (region.reports >= lasting_reports && region.last - region.first.tick >= lasting_ticks &&
					(!oldest || region.first.tick < oldest->tick))
					oldest = region.first;
			}
			return oldest;
		}
		// Older runs retain one representative per region for the log.
		template <typename Passed>
		void clear(Passed passed)
		{
			for (std::uint32_t i = 0; i < m_count; ++i)
				passed(m_open[i]);
			for (const auto& prior : m_older)
				if (prior.reports)
					passed(prior.first);
			m_count = m_newest = 0;
			m_older = {};
			m_agreed.fill(-1);
		}

	private:
		// The regions in which the comparison differs and that have not agreed at a later tick.
		std::uint32_t standing(const comparison& differing) const noexcept
		{
			std::uint32_t regions = 0;
			for (std::uint32_t k = 0; k < 3; ++k)
				if ((differing.mask >> k) & 1u && differing.local[k] != differing.remote[k] && m_agreed[k] < differing.tick)
					regions |= 1u << k;
			return regions;
		}

		std::array<std::int64_t, 3> m_agreed{-1, -1, -1}; // the newest tick at which each region agreed
		std::uint32_t m_newest = 0;                       // the newest compared tick
		struct run
		{
			comparison first{};
			std::uint32_t last = 0, reports = 0;
			void add(const comparison& value, std::int64_t agreed) noexcept
			{
				if (agreed >= last)
					reports = 0;
				if (!reports || value.tick < first.tick)
					first = value;
				last = std::max(last, value.tick);
				++reports;
			}
		};
		std::array<run, 3> m_older{};
		std::array<comparison, 2 * late_ticks> m_open{};
		std::uint32_t m_count = 0;
	};

	std::string mismatch_row(std::uint32_t session, std::uint32_t role, const comparison& compared, std::string_view cpu);
	// A difference that did not end the set.
	std::string passing_difference_row(const comparison& compared);

} // namespace pbd::confirmed_hash
