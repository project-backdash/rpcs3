#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <cstdint>
#include <vector>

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
			m_newest = std::max(m_newest, tick);
			for (std::uint32_t k = 0; k < 3; ++k)
				if ((mask >> k) & 1u && local[k] != unread_region && local[k] == remote[k])
					m_agreed[k] = std::max<std::int64_t>(m_agreed[k], tick);
		}
		void differ(const comparison& compared)
		{
			m_newest = std::max(m_newest, compared.tick);
			m_open.push_back(compared);
		}
		bool empty() const noexcept
		{
			return m_open.empty();
		}
		// Gives `overtaken` the differences whose regions all agreed at a later tick. Returns the oldest difference of a region
		// that lasted and is still there. Only ticks whose reports have all come, or can come no more, count towards that: an
		// agreement among them that arrives late is always heard first.
		template <typename Overtaken>
		std::optional<comparison> lasting(Overtaken overtaken)
		{
			std::erase_if(m_open, [&](const comparison& differing)
				{
					if (standing(differing))
						return false;
					overtaken(differing);
					return true;
				});
			const comparison* oldest = nullptr;
			for (std::uint32_t k = 0; k < 3; ++k)
			{
				const comparison* first = nullptr;
				std::uint32_t last = 0, reports = 0;
				for (const comparison& differing : m_open)
				{
					if (!((standing(differing) >> k) & 1u) || m_newest - differing.tick < late_ticks)
						continue;
					if (!first || differing.tick < first->tick)
						first = &differing;
					last = std::max(last, differing.tick);
					++reports;
				}
				if (first && last - first->tick >= lasting_ticks && reports >= lasting_reports && (!oldest || first->tick < oldest->tick))
					oldest = first;
			}
			return oldest ? std::optional<comparison>(*oldest) : std::nullopt;
		}
		// Gives every difference still open to `passed` and forgets it.
		template <typename Passed>
		void clear(Passed passed)
		{
			for (const comparison& differing : m_open)
				passed(differing);
			m_open.clear();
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
		std::vector<comparison> m_open;
	};

	std::string mismatch_row(std::uint32_t session, std::uint32_t role, const comparison& compared, std::string_view cpu);
	// A difference that did not end the set.
	std::string passing_difference_row(const comparison& compared);

} // namespace pbd::confirmed_hash
