#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace pbd::practice::rolling
{
	// Practice has no end, so only its last Capacity frames are kept, each in the slot its number gives. A slot is tagged with
	// the frame it holds and the branch that frame was played in. A new frame takes a slot over only when the thread that writes
	// the log has passed the old one (written_through); a rewind, which first waits for that thread, begins a new branch, and
	// the frames after it no longer count.
	template <std::uint32_t Capacity>
	class window
	{
		static_assert(Capacity > 1 && (Capacity & (Capacity - 1)) == 0);
		struct tag
		{
			std::uint32_t index = 0;
			std::uint64_t branch = 0;
		};
		std::array<tag, Capacity> m_tags{};
		std::uint64_t m_branch = 1;

	public:
		static constexpr std::size_t capacity = Capacity;
		static constexpr std::uint32_t slot(std::uint32_t index) noexcept
		{
			return index & (Capacity - 1);
		}
		bool owns(std::uint32_t index) const noexcept
		{
			const auto& tag = m_tags[slot(index)];
			return tag.branch == m_branch && tag.index == index;
		}
		bool reclaimable(std::uint32_t index, std::uint32_t written_through) const noexcept
		{
			const auto& tag = m_tags[slot(index)];
			return tag.branch != m_branch || tag.index == index || tag.index < written_through;
		}
		bool claim(std::uint32_t index, std::uint32_t written_through) noexcept
		{
			if (!reclaimable(index, written_through))
				return false;
			m_tags[slot(index)] = {index, m_branch};
			return true;
		}
		bool can_branch() const noexcept
		{
			return m_branch != std::numeric_limits<std::uint64_t>::max();
		}
		bool begin_branch() noexcept
		{
			if (!can_branch())
				return false;
			++m_branch;
			return true;
		}
	};
} // namespace pbd::practice::rolling
