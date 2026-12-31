#pragma once

// The combat memory of the last ticks of an online session, as the tick record hashed it. When the two games differ, the
// ticks up to the first different one go into mismatch-<tick>.bin, so the stop can be explained afterwards.
// See docs/design/session-input-records.md.

#include "Emu/PBD/core/session/pbd_mismatch_bundle.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <span>
#include <utility>
#include <vector>

namespace pbd::session_runtime
{
	class combat_history
	{
	public:
		// The three regions of combat_regions, and what else the game and the host held at that boundary.
		struct slot
		{
			u32 tag = 0; // the tick + 1; 0 = none
			std::array<u8, combat_regions[0].second> r0{};
			std::array<u8, combat_regions[1].second> r1{};
			std::array<u8, combat_regions[2].second> r2{};
			pbd::mismatch_bundle::transition transition{};

			void keep(u32 region, std::span<const u8> bytes) noexcept
			{
				const std::span<u8> to = region == 0 ? std::span<u8>(r0) : region == 1 ? std::span<u8>(r1) :
				                                                                         std::span<u8>(r2);
				std::memcpy(to.data(), bytes.data(), std::min(bytes.size(), to.size()));
			}
		};

		// Takes about a megabyte, so an online session does it before its first tick. False without the memory: nothing is
		// kept, and the state hashes are compared as ever.
		bool prepare() noexcept
		{
			try
			{
				m_slots.resize(kept_ticks + 3 * context);
				return true;
			}
			catch (const std::bad_alloc&)
			{
				return false;
			}
		}
		// The slot this tick writes, in place of an older one.
		slot* claim(u32 tick) noexcept
		{
			if (m_slots.empty())
				return nullptr;
			auto& out = m_slots[tick % kept_ticks];
			out.tag = tick + 1;
			return &out;
		}
		// The slot this tick wrote, while it is kept.
		slot* find(u32 tick) noexcept
		{
			if (m_slots.empty() || m_slots[tick % kept_ticks].tag != tick + 1)
				return nullptr;
			return &m_slots[tick % kept_ticks];
		}
		// Keep the earliest unresolved tick in each region beyond the ordinary ring's lifetime.
		void preserve(u32 region, u32 tick) noexcept
		{
			if (m_slots.empty())
				return;
			auto* saved = m_slots.data() + kept_ticks + region * context;
			if (m_pinned[region] == tick + 1)
				return;
			// A late report can move the first tick into the old window. Its preceding context differs.
			m_pinned[region] = tick + 1;
			for (u32 back = 0; back < context && back <= tick; ++back)
				if (const auto* source = find(tick - back))
					saved[(tick - back) % context] = *source;
		}
		// Whether to write the mismatch at tick `failing`. The first one that is found is the one that matters.
		bool take_mismatch(s32 failing) noexcept
		{
			return failing >= 0 && !m_slots.empty() && !std::exchange(m_written, true);
		}
		pbd::mismatch_bundle::result write(pbd::diagnostic_output& out, s32 failing) const
		{
			return pbd::mismatch_bundle::write(out, failing, [this](u32 tick) -> const slot&
				{
					const auto& recent = m_slots[tick % kept_ticks];
					if (recent.tag != tick + 1)
						for (u32 region = 0; region < 3; ++region)
						{
							const auto& saved = m_slots[kept_ticks + region * context + tick % context];
							if (saved.tag == tick + 1)
								return saved;
						}
					return recent;
				});
		}

	private:
		static constexpr u32 kept_ticks = 128, context = 17;
		std::vector<slot> m_slots;
		std::array<u32, 3> m_pinned{};
		bool m_written = false;
	};

	// A bundle and its stop marker fit the run's mismatch reserve, which no trace can spend.
	static_assert(8 + 4 +
					  17 * (4 + sizeof(combat_history::slot::r0) + sizeof(combat_history::slot::r1) + sizeof(combat_history::slot::r2) +
							   sizeof(combat_history::slot::transition)) +
					  128 <=
				  pbd::diagnostics::mismatch_reserve);
} // namespace pbd::session_runtime
