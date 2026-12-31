#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace pbd::match_indicators
{
	using u32 = std::uint32_t;
	struct choices
	{
		bool combo = true, punish = true, counter = true;
		constexpr bool any() const noexcept
		{
			return combo || punish || counter;
		}
		bool operator==(const choices&) const = default;
	};

	struct indicator
	{
		u32 hits = 0, damage = 0;
		bool punish = false, counter = false;
		bool operator==(const indicator&) const = default;
	};
	using picture = std::array<indicator, 2>;

	// A change while the menu is open hides the selected parts immediately, including on a paused picture.
	constexpr picture shown(picture value, choices enabled) noexcept
	{
		for (auto& side : value)
		{
			if (!enabled.combo)
				side.hits = side.damage = 0;
			side.punish &= enabled.punish;
			side.counter &= enabled.counter;
		}
		return value;
	}

	// One word for both sides, so even a trade arrives in one picture. The upper 16 bits identify a run of
	// observation. Switching everything off invalidates an in-flight publication, even if enabled again during pause.
	class display
	{
		using bits = std::uint64_t;
		static_assert(std::atomic<bits>::is_always_lock_free && std::atomic<u32>::is_always_lock_free);
		std::atomic<u32> settings{7};
		std::atomic<bits> image{0};
		static constexpr bits pack(indicator side) noexcept
		{
			if (side.hits > 1023 || side.damage > 4095)
				side.hits = side.damage = 0;
			return side.hits | (side.damage << 10) | (u32{side.punish} << 22) | (u32{side.counter} << 23);
		}
		static constexpr indicator unpack(bits value) noexcept
		{
			const u32 word = static_cast<u32>(value);
			return {word & 1023, (word >> 10) & 4095, (word & (1u << 22)) != 0, (word & (1u << 23)) != 0};
		}

	public:
		// The settings owner is the only writer of the switches.
		void choose(choices value) noexcept
		{
			const u32 flags = u32{value.combo} | (u32{value.punish} << 1) | (u32{value.counter} << 2);
			const u32 old = token();
			settings.store((old & ~7u) + ((!flags && (old & 7)) ? 8u : 0u) + flags, std::memory_order_release);
		}
		u32 token() const noexcept
		{
			return settings.load(std::memory_order_acquire);
		}
		static constexpr bool enabled(u32 token) noexcept
		{
			return (token & 7) != 0;
		}
		void publish(u32 token, picture value) noexcept
		{
			image.store((bits{token >> 3} << 48) | (pack(value[1]) << 24) | pack(value[0]), std::memory_order_release);
		}
		void clear() noexcept
		{
			image.store(0, std::memory_order_release);
		}
		picture read() const noexcept
		{
			const bits value = image.load(std::memory_order_acquire);
			const u32 flags = token();
			if ((value >> 48) != ((flags >> 3) & 0xffff))
				return {};
			return shown({unpack(value), unpack(value >> 24)}, {(flags & 1) != 0, (flags & 2) != 0, (flags & 4) != 0});
		}
	};

	inline display output;
} // namespace pbd::match_indicators
